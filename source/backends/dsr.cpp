// SPDX-License-Identifier: MPL-2.0

// DSR (Demirolcen Screen Reader) takes requests from applications over a named
// pipe that it opens in each Windows session. A connection carries one request
// message and one reply message. The protocol is described in the "Channel
// protocol" section of https://dsr.demirolcen.net/sdk/client-api. This backend
// speaks it directly, so DSR's client DLL is not needed.

#ifdef _WIN32
#include "../backend.h"
#include "../backend_catalog.h"
#include "../logging.h"
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <expected>
#include <fmt/xchar.h>
#include <optional>
#include <simdutf.h>
#include <string>
#include <string_view>
#include <tchar.h>
#include <utility>
#include <windows.h>

namespace {
using Clock = std::chrono::steady_clock;

enum class Request : std::uint16_t {
  Ping = 1,
  Speak = 2,
  CancelSpeech = 3,
  Braille = 4,
};

constexpr std::string_view magic = "DSRC";
constexpr std::uint16_t protocol_version = 1;
constexpr std::size_t header_size = 16;
constexpr std::size_t reply_size = 16;
// Later protocol versions may append fields to the reply; they are ignored.
constexpr std::size_t reply_buffer_size = 128;
constexpr std::uint32_t interrupt_flag = 1;
// DSR refuses longer text. A request over its size limit is dropped without a
// reply, so longer text is never sent.
constexpr std::size_t max_text_units = 32768;
// A call, including any wait while DSR serves another client, ends within
// this time, so an unresponsive DSR cannot block the caller.
constexpr std::chrono::milliseconds call_timeout{500};

class UniqueHandle {
public:
  explicit UniqueHandle(HANDLE handle) noexcept : handle(handle) {}
  UniqueHandle(const UniqueHandle &) = delete;
  UniqueHandle &operator=(const UniqueHandle &) = delete;
  UniqueHandle(UniqueHandle &&) = delete;
  UniqueHandle &operator=(UniqueHandle &&) = delete;
  ~UniqueHandle() {
    if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
      CloseHandle(handle);
  }

  [[nodiscard]] HANDLE get() const noexcept { return handle; }

private:
  HANDLE handle;
};

[[nodiscard]] std::optional<std::wstring> pipe_name() {
  DWORD session = 0;
  if (ProcessIdToSessionId(GetCurrentProcessId(), &session) == 0)
    return std::nullopt;
  return fmt::format(_T("\\\\.\\pipe\\DemirolcenScreenReader.Controller.{}"),
                     session);
}

void append_le(std::string &out, std::uint32_t value, std::size_t size) {
  for (std::size_t i = 0; i < size; ++i) {
    out.push_back(static_cast<char>(value & 0xFFU));
    value >>= 8U;
  }
}

[[nodiscard]] std::uint32_t read_le(std::string_view bytes) noexcept {
  std::uint32_t value = 0;
  unsigned shift = 0;
  for (const char byte : bytes) {
    value |= static_cast<std::uint32_t>(static_cast<unsigned char>(byte))
             << shift;
    shift += 8;
  }
  return value;
}

[[nodiscard]] std::string encode(Request request, std::uint32_t flags,
                                 std::string_view payload) {
  std::string message;
  message.reserve(header_size + payload.size());
  message.append(magic);
  append_le(message, protocol_version, 2);
  append_le(message, std::to_underlying(request), 2);
  append_le(message, flags, 4);
  append_le(message, static_cast<std::uint32_t>(payload.size()), 4);
  message.append(payload);
  return message;
}

[[nodiscard]] DWORD parse_reply(std::string_view reply, Request request) {
  if (reply.size() < reply_size || !reply.starts_with(magic))
    return ERROR_INVALID_DATA;
  const auto version = read_le(reply.substr(4, 2));
  const auto kind = read_le(reply.substr(6, 2));
  // Kind 0 answers a request that DSR could not read.
  if (version == 0 || (kind != 0 && kind != std::to_underlying(request)))
    return ERROR_INVALID_DATA;
  return read_le(reply.substr(8, 4));
}

[[nodiscard]] DWORD remaining_ms(Clock::time_point deadline) {
  const auto left = std::chrono::ceil<std::chrono::milliseconds>(
      deadline - Clock::now());
  return left.count() > 0 ? static_cast<DWORD>(left.count()) : 0;
}

[[nodiscard]] std::expected<HANDLE, DWORD>
open_pipe(const std::wstring &name, Clock::time_point deadline) {
  // The pipe does not grant GENERIC_WRITE. SECURITY_IDENTIFICATION keeps DSR
  // from impersonating the caller.
  constexpr DWORD access =
      GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES;
  constexpr DWORD flags =
      FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION;
  while (true) {
    HANDLE pipe = CreateFile(name.c_str(), access, 0, nullptr, OPEN_EXISTING,
                             flags, nullptr);
    if (pipe != INVALID_HANDLE_VALUE)
      return pipe;
    if (const DWORD error = GetLastError(); error != ERROR_PIPE_BUSY)
      return std::unexpected(error);
    // DSR is serving another client. WaitNamedPipe takes 0 to mean the pipe's
    // default timeout, so give up here instead of passing it.
    const DWORD left = remaining_ms(deadline);
    if (left == 0)
      return std::unexpected(DWORD{ERROR_TIMEOUT});
    if (WaitNamedPipe(name.c_str(), left) == 0) {
      const DWORD error = GetLastError();
      return std::unexpected(error == ERROR_SEM_TIMEOUT ? DWORD{ERROR_TIMEOUT}
                                                        : error);
    }
  }
}

// Sends one request and returns ERROR_SUCCESS, the status DSR replied with, or
// the error that kept the request from being answered.
[[nodiscard]] DWORD call(const std::wstring &name, Request request,
                         std::uint32_t flags = 0,
                         std::string_view payload = {}) {
  const auto deadline = Clock::now() + call_timeout;
  const auto opened = open_pipe(name, deadline);
  if (!opened)
    return opened.error();
  const UniqueHandle pipe{*opened};
  DWORD mode = PIPE_READMODE_MESSAGE;
  if (SetNamedPipeHandleState(pipe.get(), &mode, nullptr, nullptr) == 0)
    return GetLastError();
  const UniqueHandle event{CreateEvent(nullptr, TRUE, FALSE, nullptr)};
  if (event.get() == nullptr)
    return GetLastError();
  std::string message = encode(request, flags, payload);
  std::array<char, reply_buffer_size> reply{};
  OVERLAPPED overlapped{};
  overlapped.hEvent = event.get();
  // The count is only final once GetOverlappedResult sets it below.
  DWORD read = 0;
  if (TransactNamedPipe(pipe.get(), message.data(),
                        static_cast<DWORD>(message.size()), reply.data(),
                        static_cast<DWORD>(reply.size()), &read,
                        &overlapped) == 0) {
    const DWORD error = GetLastError();
    if (error != ERROR_IO_PENDING && error != ERROR_MORE_DATA)
      return error;
  }
  if (WaitForSingleObject(event.get(), remaining_ms(deadline)) !=
      WAIT_OBJECT_0) {
    CancelIoEx(pipe.get(), &overlapped);
    // The buffers must outlive the cancelled transaction.
    GetOverlappedResult(pipe.get(), &overlapped, &read, TRUE);
    return ERROR_TIMEOUT;
  }
  if (GetOverlappedResult(pipe.get(), &overlapped, &read, FALSE) == 0) {
    if (const DWORD error = GetLastError(); error != ERROR_MORE_DATA)
      return error;
  }
  return parse_reply(std::string_view{reply.data(), read}, request);
}

// failure is the error an operation reports when DSR is running but the
// request still failed.
[[nodiscard]] BackendError to_backend_error(DWORD status,
                                            BackendError failure) noexcept {
  switch (status) {
  case ERROR_FILE_NOT_FOUND:     // DSR is not running in this session.
  case ERROR_ACCESS_DENIED:      // DSR does not accept this process.
  case ERROR_BROKEN_PIPE:        // DSR closed the pipe during the call.
  case ERROR_PIPE_NOT_CONNECTED: // Likewise.
  case ERROR_NO_DATA:            // Likewise.
    return BackendError::BackendNotAvailable;
  default:
    return failure;
  }
}
} // namespace

class DsrBackend final : public TextToSpeechBackend {
private:
  std::wstring pipe;
  std::atomic_flag initialized;

  [[nodiscard]] BackendResult<> send(Request request, BackendError failure,
                                     std::uint32_t flags = 0,
                                     std::string_view payload = {}) const {
    if (!initialized.test(std::memory_order_acquire))
      return std::unexpected(BackendError::NotInitialized);
    if (simdutf::utf16_length_from_utf8(payload.data(), payload.size()) >
        max_text_units)
      return std::unexpected(failure);
    if (const DWORD status = call(pipe, request, flags, payload);
        status != ERROR_SUCCESS)
      return std::unexpected(to_backend_error(status, failure));
    return {};
  }

public:
  ~DsrBackend() override = default;

  [[nodiscard]] std::string_view get_name() const override { return "DSR"; }

  [[nodiscard]] std::bitset<64> get_features() const override {
    using namespace BackendFeature;
    std::bitset<64> features;
    if (const auto name = pipe_name();
        name && call(*name, Request::Ping) == ERROR_SUCCESS)
      features |= IS_SUPPORTED_AT_RUNTIME;
    features |=
        SUPPORTS_SPEAK | SUPPORTS_BRAILLE | SUPPORTS_OUTPUT | SUPPORTS_STOP;
    return features |= IS_SCREEN_READER;
  }

  BackendResult<> initialize() override {
    static const LogSource log{"DSR"};
    if (initialized.test(std::memory_order_acquire))
      return std::unexpected(BackendError::AlreadyInitialized);
    auto name = pipe_name();
    if (!name)
      return std::unexpected(BackendError::BackendNotAvailable);
    if (const DWORD status = call(*name, Request::Ping);
        status != ERROR_SUCCESS) {
      log.debug(_T("DSR did not answer on {} (error {})"), *name, status);
      return std::unexpected(BackendError::BackendNotAvailable);
    }
    pipe = std::move(*name);
    initialized.test_and_set(std::memory_order_release);
    return {};
  }

  BackendResult<> speak(std::string_view text, bool interrupt) override {
    return send(Request::Speak, BackendError::SpeakFailure,
                interrupt ? interrupt_flag : 0, text);
  }

  BackendResult<> braille(std::string_view text) override {
    return send(Request::Braille, BackendError::InternalBackendError, 0, text);
  }

  BackendResult<> output(std::string_view text, bool interrupt) override {
    if (const auto res = speak(text, interrupt); !res)
      return res;
    return send(Request::Braille, BackendError::SpeakFailure, 0, text);
  }

  BackendResult<> stop() override {
    return send(Request::CancelSpeech, BackendError::InternalBackendError);
  }
};

REGISTER_BACKEND_WITH_ID(DsrBackend, Backends::DSR, "DSR", 101);
#endif
