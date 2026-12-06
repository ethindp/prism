// SPDX-License-Identifier: MPL-2.0

#ifdef _WIN32
#include "../backend.h"
#include "../backend_catalog.h"
#include <array>
#include <atlbase.h>
#include <atomic>
#include <bitset>
#include <cstddef>
#include <cstring>
#include <memory>
#include <simdutf.h>
#include <span>
#include <string>
#include <string_view>
#include <tchar.h>
#include <windows.h>

namespace {
using tstring = std::basic_string<TCHAR>;

constexpr auto mapping_name = _T("Dolphin_API32_SHARE_V101");
constexpr auto event_name = _T("Dolphin_API32_EVENT_V101");
constexpr auto semaphore_name = _T("aDolAPI95S2");
constexpr UINT request_message = WM_USER + 20;
constexpr DWORD payload_capacity = 4068;
constexpr auto max_text_length = (payload_capacity / sizeof(TCHAR)) - 1;
constexpr DWORD version_property = MAXDWORD;
constexpr DWORD pending_result = MAXDWORD;
constexpr DWORD speak_command = 1;
constexpr DWORD mute_action = 141;
constexpr DWORD screen_reader_system = 1;
constexpr DWORD supernova_system = 4;

// The 25.06 readers are 32-bit processes. The window handle in the mapping
// occupies four bytes regardless of the architecture of the client.
struct SharedMemory {
  DWORD window;
  DWORD system;
  DWORD sequence;
  DWORD result;
  DWORD identifier;
  DWORD capacity;
  DWORD size;
  std::array<std::byte, payload_capacity> payload;
};

static_assert(sizeof(TCHAR) == sizeof(char16_t));
static_assert(sizeof(SharedMemory) == 4096);
static_assert(offsetof(SharedMemory, system) == 4);
static_assert(offsetof(SharedMemory, sequence) == 8);
static_assert(offsetof(SharedMemory, result) == 12);
static_assert(offsetof(SharedMemory, identifier) == 16);
static_assert(offsetof(SharedMemory, capacity) == 20);
static_assert(offsetof(SharedMemory, size) == 24);
static_assert(offsetof(SharedMemory, payload) == 28);

struct UnmapViewDeleter {
  void operator()(SharedMemory *view) const noexcept { UnmapViewOfFile(view); }
};
using MappingView = std::unique_ptr<SharedMemory, UnmapViewDeleter>;

struct Endpoint {
  HWND window = nullptr;
  DWORD process = 0;

  bool operator==(const Endpoint &) const = default;
};

// Check: do these have to be 4 bytes?
enum class Operation : std::uint8_t {
  GetProperty = 7,
  Action = 9,
  Command = 11
};

MappingView map_shared_memory(DWORD access) {
  const CHandle mapping{OpenFileMapping(access, FALSE, mapping_name)};
  if (mapping.m_h == nullptr)
    return {};
  return MappingView{static_cast<SharedMemory *>(
      MapViewOfFile(mapping.m_h, access, 0, 0, sizeof(SharedMemory)))};
}

Endpoint get_endpoint(const SharedMemory &shared) noexcept {
  if (shared.capacity != payload_capacity ||
      (shared.system != screen_reader_system &&
       shared.system != supernova_system))
    return {};
  auto *const window = static_cast<HWND>(ULongToHandle(shared.window));
  DWORD process = 0;
  if (GetWindowThreadProcessId(window, &process) == 0)
    return {};
  return {.window = window, .process = process};
}

// Hold the semaphore across all requests belonging to an operation, including
// cancellation followed by speech. Do not retain a mapping between calls:
// doing so can keep the old section alive after the reader terminates.
class Connection {
private:
  CHandle semaphore;
  CHandle event;
  MappingView shared;
  Endpoint endpoint;
  bool acquired = false;

public:
  Connection() = default;
  Connection(const Connection &) = delete;
  Connection &operator=(const Connection &) = delete;
  Connection(Connection &&) = delete;
  Connection &operator=(Connection &&) = delete;
  ~Connection() {
    if (acquired)
      ReleaseSemaphore(semaphore.m_h, 1, nullptr);
  }

  [[nodiscard]] Endpoint peer() const noexcept { return endpoint; }

  BackendResult<> open(Endpoint expected = {}) {
    shared = map_shared_memory(FILE_MAP_WRITE);
    if (!shared || get_endpoint(*shared).window == nullptr)
      return std::unexpected(BackendError::BackendNotAvailable);
    event.Attach(
        OpenEvent(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, event_name));
    if (event.m_h == nullptr)
      return std::unexpected(BackendError::BackendNotAvailable);
    // The reader creates the section and event, but clients create the
    // semaphore. Opening an existing semaphore alone would exclude the first
    // client.
    semaphore.Attach(CreateSemaphore(nullptr, 1, 1, semaphore_name));
    if (semaphore.m_h == nullptr ||
        WaitForSingleObject(semaphore.m_h, 100) != WAIT_OBJECT_0)
      return std::unexpected(BackendError::InternalBackendError);
    acquired = true;
    endpoint = get_endpoint(*shared);
    if (endpoint.window == nullptr ||
        (expected.window != nullptr && endpoint != expected))
      return std::unexpected(BackendError::BackendNotAvailable);
    return {};
  }

  BackendResult<> request(Operation operation, DWORD identifier,
                          std::span<const std::byte> input = {},
                          std::span<std::byte> output = {}) {
    if (get_endpoint(*shared) != endpoint)
      return std::unexpected(BackendError::BackendNotAvailable);
    const auto size = input.empty() ? output.size() : input.size();
    if (size > shared->payload.size())
      return std::unexpected(BackendError::InvalidParam);

    // The event has no response sequence of its own. A timed-out request
    // cannot safely be replaced until the reader has acknowledged it.
    const auto previous_sequence = shared->sequence;
    const auto previous_result = shared->result;
    const auto previous_event = WaitForSingleObject(event.m_h, 0);
    if (previous_event == WAIT_FAILED)
      return std::unexpected(BackendError::InternalBackendError);
    if (previous_result == pending_result ||
        (previous_sequence != 0 && previous_event != WAIT_OBJECT_0))
      return std::unexpected(BackendError::BackendEnteredUndefinedState);
    if (ResetEvent(event.m_h) == FALSE)
      return std::unexpected(BackendError::InternalBackendError);

    auto sequence = previous_sequence + 1;
    if (sequence == 0)
      ++sequence;
    shared->sequence = sequence;
    shared->identifier = identifier;
    shared->size = static_cast<DWORD>(size);
    shared->result = pending_result;
    if (!input.empty())
      std::memcpy(shared->payload.data(), input.data(), input.size());
    if (PostMessage(
            endpoint.window, request_message, static_cast<WPARAM>(operation),
            static_cast<LPARAM>(static_cast<LONG>(sequence))) == FALSE) {
      // Restore the preceding completed request. No new message was posted.
      shared->sequence = previous_sequence;
      shared->result = previous_result;
      if (previous_event == WAIT_OBJECT_0)
        SetEvent(event.m_h);
      return std::unexpected(BackendError::BackendNotAvailable);
    }
    const auto timeout = operation == Operation::GetProperty ? 1000UL : 2000UL;
    const auto wait = WaitForSingleObject(event.m_h, timeout);
    if (get_endpoint(*shared) != endpoint)
      return std::unexpected(BackendError::BackendNotAvailable);
    if (wait != WAIT_OBJECT_0 || shared->sequence != sequence ||
        shared->result == pending_result)
      return std::unexpected(BackendError::BackendEnteredUndefinedState);
    switch (shared->result) {
    case 0:
      if (!output.empty()) {
        if (shared->size != output.size())
          return std::unexpected(BackendError::InternalBackendError);
        std::memcpy(output.data(), shared->payload.data(), output.size());
      }
      return {};
    case 1:
      return std::unexpected(BackendError::BackendNotAvailable);
    case 2:
      return std::unexpected(BackendError::NotImplemented);
    case 3:
      return std::unexpected(BackendError::InvalidParam);
    case 6:
      if (operation == Operation::Command)
        return std::unexpected(BackendError::SpeakFailure);
      break;
    default:
      break;
    }
    return std::unexpected(BackendError::InternalBackendError);
  }
};
} // namespace

class DolphinBackend final : public TextToSpeechBackend {
private:
  std::atomic_flag initialized;
  Endpoint endpoint;

public:
  ~DolphinBackend() override = default;

  [[nodiscard]] std::string_view get_name() const override { return "Dolphin"; }

  [[nodiscard]] std::bitset<64> get_features() const override {
    using namespace BackendFeature;
    std::bitset<64> features = SUPPORTS_SPEAK | SUPPORTS_OUTPUT | SUPPORTS_STOP;
    const auto shared = map_shared_memory(FILE_MAP_READ);
    if (shared && get_endpoint(*shared).window != nullptr) {
      const CHandle event{OpenEvent(SYNCHRONIZE, FALSE, event_name)};
      if (event.m_h != nullptr)
        features |= IS_SUPPORTED_AT_RUNTIME;
    }
    return features |= IS_SCREEN_READER;
  }

  BackendResult<> initialize() override {
    if (initialized.test())
      return std::unexpected(BackendError::AlreadyInitialized);
    Connection connection;
    if (const auto res = connection.open(); !res)
      return res;
    DWORD version = 0;
    if (const auto res =
            connection.request(Operation::GetProperty, version_property, {},
                               std::as_writable_bytes(std::span{&version, 1}));
        !res)
      return res;
    if (version != 3)
      return std::unexpected(BackendError::BackendNotAvailable);
    endpoint = connection.peer();
    initialized.test_and_set();
    return {};
  }

  BackendResult<> speak(std::string_view text, bool interrupt) override {
    if (!initialized.test())
      return std::unexpected(BackendError::NotInitialized);
    const auto len = simdutf::utf16_length_from_utf8(text.data(), text.size());
    if (len > max_text_length)
      return std::unexpected(BackendError::SpeakFailure);
    tstring wstr(len, _T('\0'));
    if (!wstr.empty() && simdutf::convert_valid_utf8_to_utf16(
                             text.data(), text.size(),
                             reinterpret_cast<char16_t *>(wstr.data())) != len)
      return std::unexpected(BackendError::InvalidUtf8);
    Connection connection;
    if (const auto res = connection.open(endpoint); !res)
      return res;
    if (interrupt) {
      if (const auto res = connection.request(Operation::Action, mute_action);
          !res)
        return res;
    }
    if (wstr.empty())
      return {};
    // The 25.06 readers acknowledge intermediate fragments without retaining
    // them. Each speech command must fit in the section in its entirety.
    return connection.request(
        Operation::Command, speak_command,
        std::as_bytes(std::span{wstr.c_str(), wstr.size() + 1}));
  }

  BackendResult<> output(std::string_view text, bool interrupt) override {
    return speak(text, interrupt);
  }

  BackendResult<> stop() override {
    if (!initialized.test())
      return std::unexpected(BackendError::NotInitialized);
    Connection connection;
    if (const auto res = connection.open(endpoint); !res)
      return res;
    return connection.request(Operation::Action, mute_action);
  }
};

REGISTER_BACKEND_WITH_ID(DolphinBackend, Backends::Dolphin, "Dolphin", 99);
#endif
