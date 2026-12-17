// SPDX-License-Identifier: MPL-2.0

#ifdef _WIN32
#include "../annotations.h"
#include "../backend.h"
#include "../backend_catalog.h"
#include <simdutf.h>
#ifdef _MSC_VER
#pragma warning(push, 0)
#pragma warning(disable : 28182)
#endif
#include <moodycamel/concurrentqueue.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#include <UIAutomation.h>
#include <UIAutomationCore.h>
#include <UIAutomationCoreApi.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <fmt/xchar.h>
#include <moderncom/com_ptr.h>
#include <moderncom/interfaces.h>
#include <optional>
#include <stop_token>
#include <string>
#include <tchar.h>
#include <thread>
#include <variant>
#include <windows.h>

using namespace belt::com;

namespace {
constexpr auto WM_UIA_EXECUTE_COMMAND = WM_USER + 1;
constexpr auto WM_UIA_SHUTDOWN = WM_USER + 2;

template <class... Ts> struct overloaded : Ts... {
  using Ts::operator()...;
};

struct handle_guard {
  HANDLE h{};
  ~handle_guard() {
    if (h != nullptr && h != INVALID_HANDLE_VALUE)
      CloseHandle(h);
  }
  handle_guard(HANDLE h) : h(h) {}
  handle_guard(const handle_guard &) = delete;
  handle_guard &operator=(const handle_guard &) = delete;
  handle_guard(handle_guard &&) = delete;
  handle_guard &operator=(handle_guard &&) = delete;
};

struct SpeakCommand {
  std::wstring text;
  bool interrupt{};
};

struct StopCommand {};

using Command = std::variant<SpeakCommand, StopCommand>;
using ClientsAreListeningFn = BOOL(WINAPI *)();

struct UiaRuntime final {
  HMODULE module{};
  ClientsAreListeningFn clients_are_listening{};

  UiaRuntime() noexcept
      : module(LoadLibraryExW(_T("uiautomationcore.dll"), nullptr,
                              LOAD_LIBRARY_SEARCH_SYSTEM32)) {
    if (module == nullptr) {
      return;
    }

    clients_are_listening = reinterpret_cast<ClientsAreListeningFn>(
        GetProcAddress(module, "UiaClientsAreListening"));
  }

  ~UiaRuntime() {
    if (module != nullptr) {
      FreeLibrary(module);
    }
  }

  UiaRuntime(const UiaRuntime &) = delete;
  UiaRuntime &operator=(const UiaRuntime &) = delete;
  UiaRuntime(UiaRuntime &&) = delete;
  UiaRuntime &operator=(UiaRuntime &&) = delete;

  [[nodiscard]] bool available() const noexcept {
    return clients_are_listening != nullptr;
  }

  [[nodiscard]] bool clients_active() const noexcept {
    return available() && clients_are_listening() != FALSE;
  }
};

class UiaNotificationProvider
    : public object<UiaNotificationProvider, IRawElementProviderSimple> {
private:
  std::atomic<HWND> hwnd;

public:
  explicit UiaNotificationProvider(HWND hwnd) noexcept : hwnd{hwnd} {}

  HRESULT STDMETHODCALLTYPE
  get_ProviderOptions(ProviderOptions *pRetVal) noexcept override {
    if (pRetVal == nullptr)
      return E_POINTER;
    *pRetVal =
        (ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetPatternProvider(
      [[maybe_unused]] PATTERNID pid, IUnknown **pRetVal) noexcept override {
    if (pRetVal == nullptr)
      return E_POINTER;
    *pRetVal = nullptr;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE
  GetPropertyValue(PROPERTYID propertyId, VARIANT *pRetVal) noexcept override {
    if (pRetVal == nullptr)
      return E_POINTER;
    VariantInit(pRetVal);
    auto *const h = hwnd.load(std::memory_order_relaxed);
    switch (propertyId) {
    case UIA_ControlTypePropertyId:
      pRetVal->vt = VT_I4;
      pRetVal->lVal = UIA_CustomControlTypeId;
      break;
    case UIA_IsContentElementPropertyId:
    case UIA_IsControlElementPropertyId:
      pRetVal->vt = VT_BOOL;
      pRetVal->boolVal = VARIANT_TRUE;
      break;
    case UIA_NamePropertyId:
      pRetVal->vt = VT_BSTR;
      pRetVal->bstrVal = SysAllocString(_T("Prism Speech"));
      if (pRetVal->bstrVal == nullptr)
        return E_OUTOFMEMORY;
      break;
    case UIA_LiveSettingPropertyId:
      pRetVal->vt = VT_I4;
      pRetVal->lVal = Assertive;
      break;
    case UIA_IsKeyboardFocusablePropertyId:
      pRetVal->vt = VT_BOOL;
      pRetVal->boolVal = VARIANT_FALSE;
      break;
    case UIA_AutomationIdPropertyId:
      pRetVal->vt = VT_BSTR;
      pRetVal->bstrVal = SysAllocString(_T("PrismNotification"));
      if (pRetVal->bstrVal == nullptr)
        return E_OUTOFMEMORY;
      break;
    case UIA_ClassNamePropertyId:
      pRetVal->vt = VT_BSTR;
      pRetVal->bstrVal = SysAllocString(_T("PrismUIAProvider"));
      if (pRetVal->bstrVal == nullptr)
        return E_OUTOFMEMORY;
      break;
    case UIA_NativeWindowHandlePropertyId:
      pRetVal->vt = VT_I4;
      pRetVal->lVal = static_cast<LONG>(reinterpret_cast<INT_PTR>(h));
      break;
    default:
      break;
    }
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(
      IRawElementProviderSimple **pRetVal) noexcept override {
    if (pRetVal == nullptr)
      return E_POINTER;
    const HWND h = hwnd.load(std::memory_order_relaxed);
    return UiaHostProviderFromHwnd(h, pRetVal);
  }

  HRESULT RaiseNotification(const std::wstring &text, bool interrupt) noexcept {
    BSTR bstr_text = SysAllocString(text.c_str());
    BSTR bstr_activity = SysAllocString(_T("Prism"));
    if (bstr_text == nullptr || bstr_activity == nullptr) {
      if (bstr_text != nullptr)
        SysFreeString(bstr_text);
      if (bstr_activity != nullptr)
        SysFreeString(bstr_activity);
      return E_OUTOFMEMORY;
    }
    const auto processing = interrupt
                                ? NotificationProcessing_ImportantMostRecent
                                : NotificationProcessing_All;
    const auto hr =
        UiaRaiseNotificationEvent(this, NotificationKind_ActionCompleted,
                                  processing, bstr_text, bstr_activity);
    SysFreeString(bstr_text);
    SysFreeString(bstr_activity);
    return hr;
  }
};
} // namespace

class UiaBackend final : public ComTextToSpeechBackend {
private:
  HWND hwnd_in{};
  std::jthread thread;
  std::atomic<HWND> hwnd;
  std::atomic<HWND> host;
  std::atomic_flag initialized;
  std::atomic<UiaNotificationProvider *> provider{nullptr};
  std::wstring window_class_name;
  std::optional<bool> ready{std::nullopt};
  std::mutex ready_mtx;
  std::condition_variable ready_cv;
  moodycamel::ConcurrentQueue<Command> uia_command_queue;
  std::atomic<HDESK> target_desktop{nullptr};

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam,
                                     LPARAM lParam) {
    // NOLINTNEXTLINE(performance-no-int-to-ptr)
    auto *self = reinterpret_cast<UiaBackend *>(GetWindowLongPtr(
        hwnd, GWLP_USERDATA)); // NOLINT(performance-no-int-to-ptr)
    auto *prov = self != nullptr
                     ? self->provider.load(std::memory_order_acquire)
                     : nullptr;
    switch (msg) {
    case WM_GETOBJECT:
      if (static_cast<long>(lParam) == UiaRootObjectId && self != nullptr &&
          prov != nullptr) {
        return UiaReturnRawElementProvider(hwnd, wParam, lParam, prov);
      }
      break;
    case WM_UIA_EXECUTE_COMMAND: {
      if (self != nullptr && prov != nullptr) {
        Command command;
        while (self->uia_command_queue.try_dequeue(command)) {
          std::visit(overloaded{[prov](const SpeakCommand &cmd) {
                                  prov->RaiseNotification(cmd.text,
                                                          cmd.interrupt);
                                },
                                [prov](const StopCommand &) {
                                  prov->RaiseNotification(_T(""), true);
                                }},
                     command);
        }
      }
      return 0;
    }
    case WM_UIA_SHUTDOWN:
      PostQuitMessage(0);
      return 0;
    case WM_DESTROY:
      if (self != nullptr) {
        self->hwnd.store(nullptr, std::memory_order_release);
        if (auto *p =
                self->provider.exchange(nullptr, std::memory_order_acq_rel);
            p != nullptr) {
          UiaDisconnectProvider(p);
          p->Release();
        }
      }
      return 0;
    default:
      return DefWindowProc(hwnd, msg, wParam, lParam);
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
  }

  void thread_proc(const std::stop_token &st) {
    const auto *const desktop = target_desktop.load(std::memory_order_acquire);
    if (desktop != nullptr) {
      if (SetThreadDesktop(target_desktop) == 0) {
        CloseDesktop(target_desktop);
        target_desktop.store(nullptr, std::memory_order_release);
        {
          std::scoped_lock g(ready_mtx);
          ready = false;
        }
        ready_cv.notify_all();
        return;
      }
      CloseDesktop(target_desktop);
      target_desktop.store(nullptr, std::memory_order_release);
    }
    handle_guard stop_event(CreateEvent(nullptr, TRUE, FALSE, nullptr));
    if (stop_event.h == nullptr) {
      {
        std::scoped_lock g(ready_mtx);
        ready = false;
      }
      ready_cv.notify_all();
      return;
    }
    {
      std::stop_callback cb(st, [h = stop_event.h] { SetEvent(h); });
      const HRESULT coinit_hr = CoInitializeEx(
          nullptr, COINIT_APARTMENTTHREADED | COINIT_SPEED_OVER_MEMORY);
      const bool should_uninit = SUCCEEDED(coinit_hr);
      if (FAILED(coinit_hr) && coinit_hr != RPC_E_CHANGED_MODE) {
        {
          std::scoped_lock g(ready_mtx);
          ready = false;
        }
        ready_cv.notify_all();
        return;
      }
      const HINSTANCE hinst = GetModuleHandle(nullptr);
      window_class_name = fmt::format(_T("PrismUIANotificationWindow_{}"),
                                      reinterpret_cast<uintptr_t>(this));
      WNDCLASSEX wc{};
      wc.cbSize = sizeof(wc);
      wc.lpfnWndProc = WindowProc;
      wc.hInstance = hinst;
      wc.lpszClassName = window_class_name.c_str();
      if (!RegisterClassEx(&wc)) {
        if (should_uninit)
          CoUninitialize();
        {
          std::scoped_lock g(ready_mtx);
          ready = false;
        }
        ready_cv.notify_all();
        return;
      }
      const HWND parent = host.load(std::memory_order_relaxed);
      const HWND w = CreateWindowEx(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                    window_class_name.c_str(),
                                    _T("Prism UIA Notification"), WS_POPUP, 0,
                                    0, 0, 0, parent, nullptr, hinst, nullptr);
      hwnd.store(w, std::memory_order_relaxed);
      if (w == nullptr) {
        UnregisterClass(window_class_name.c_str(), hinst);
        if (should_uninit)
          CoUninitialize();
        {
          std::scoped_lock g(ready_mtx);
          ready = false;
        }
        ready_cv.notify_all();
        return;
      }
      SetWindowLongPtr(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
      auto holder = UiaNotificationProvider::create_instance(w);
      auto *p = holder.obj();
      holder.release();
      p->AddRef();
      provider.store(p, std::memory_order_release);
      SetWindowPos(w, nullptr, 0, 0, 0, 0,
                   SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE |
                       SWP_SHOWWINDOW);
      {
        std::scoped_lock g(ready_mtx);
        ready = true;
      }
      ready_cv.notify_all();
      MSG dummy{};
      PeekMessage(&dummy, nullptr, 0, 0, PM_NOREMOVE);
      bool quit = false;
      while (!quit) {
        const DWORD r = MsgWaitForMultipleObjectsEx(
            1, &stop_event.h, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (r == WAIT_OBJECT_0) {
          break;
        }
        if (r == WAIT_FAILED) {
          break;
        }
        MSG msg{};
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
          if (msg.message == WM_QUIT) {
            quit = true;
            break;
          }
          TranslateMessage(&msg);
          DispatchMessage(&msg);
        }
      }
      auto *prov = provider.exchange(nullptr, std::memory_order_acq_rel);
      if (prov != nullptr) {
        UiaDisconnectProvider(prov);
        prov->Release();
      }
      if (HWND h = hwnd.exchange(nullptr, std::memory_order_acq_rel)) {
        DestroyWindow(h);
      }
      UnregisterClass(window_class_name.c_str(), hinst);
      if (should_uninit)
        CoUninitialize();
    }
  }

  PRISM_SUPPRESS("f.6", "the thread is joinable and never the calling thread")
  void stop_worker() noexcept {
    thread.request_stop();
    if (HWND w = hwnd.load(std::memory_order_acquire))
      PostMessage(w, WM_UIA_SHUTDOWN, 0, 0);
    if (thread.joinable())
      thread.join();
    if (HDESK desktop =
            target_desktop.exchange(nullptr, std::memory_order_acq_rel);
        desktop != nullptr)
      CloseDesktop(desktop);
  }

  static bool is_good_window(HWND hwnd) {
    if (IsWindow(hwnd) == FALSE || IsWindowVisible(hwnd) == FALSE ||
        IsIconic(hwnd) == TRUE)
      return false;
    DWORD pid;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId())
      return false;
    const auto ex_style = GetWindowLong(hwnd, GWL_EXSTYLE);
    if ((ex_style & (WS_EX_TOOLWINDOW | WS_EX_TOPMOST)) > 0)
      return false;
    if (hwnd == GetConsoleWindow())
      return false;
    std::array<wchar_t, 256> class_name{};
    if (GetClassName(hwnd, class_name.data(),
                     static_cast<int>(class_name.size())) == 0)
      return false;
    if (wcscmp(class_name.data(), _T("ConsoleWindowClass")) == 0 ||
        wcscmp(class_name.data(), _T("CASCADIA_HOSTING_WINDOW_CLASS")) == 0)
      return false;
    return true;
  }

public:
  static constexpr bool requires_explicit_selection = true;
  UiaBackend() = default;
  UiaBackend(const UiaBackend &) = delete;
  UiaBackend &operator=(const UiaBackend &) = delete;
  UiaBackend(UiaBackend &&) = delete;
  UiaBackend &operator=(UiaBackend &&) = delete;
  ~UiaBackend() override { stop_worker(); }

  std::string_view get_name() const override { return "UIA"; }

  [[nodiscard]] std::bitset<64> get_features() const override {
    using namespace BackendFeature;
    std::bitset<64> features = SUPPORTS_SPEAK | SUPPORTS_OUTPUT |
                               SUPPORTS_STOP | REQUIRES_EXPLICIT_SELECTION;
    static const UiaRuntime uia_runtime;
    if (!uia_runtime.available()) {
      return features |= IS_SCREEN_READER;
    }
    BOOL screen_reader = FALSE;
    const bool screen_reader_enabled =
        SystemParametersInfo(SPI_GETSCREENREADER, 0, &screen_reader, 0) !=
            FALSE &&
        screen_reader != FALSE;
    if (screen_reader_enabled && uia_runtime.clients_active()) {
      features |= IS_SUPPORTED_AT_RUNTIME;
    }
    return features |= IS_SCREEN_READER;
  }

  BackendResult<> initialize() override {
    if (initialized.test())
      return std::unexpected(BackendError::AlreadyInitialized);
    stop_worker();
    std::unique_lock lock(ready_mtx);
    ready.reset();
    auto *fg = GetForegroundWindow();
    if (is_good_window(fg)) {
      hwnd_in = fg;
    } else {
      auto *active = GetActiveWindow();
      if (is_good_window(active)) {
        hwnd_in = active;
      } else {
        hwnd_in = static_cast<HWND>(INVALID_HANDLE_VALUE);
        EnumWindows(
            [](HWND hwnd, LPARAM lparam) -> BOOL {
              if (is_good_window(hwnd)) {
                // NOLINTNEXTLINE(performance-no-int-to-ptr)
                *reinterpret_cast<HWND *>(lparam) = hwnd;
                return FALSE;
              }
              return TRUE;
            },
            reinterpret_cast<LPARAM>(&hwnd_in));
      }
    }
    if (IsWindow(hwnd_in) == 0)
      return std::unexpected(BackendError::InvalidParam);
    auto *h = GetAncestor(hwnd_in, GA_ROOTOWNER);
    if (h == nullptr)
      h = hwnd_in;
    host.store(h, std::memory_order_relaxed);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId())
      return std::unexpected(BackendError::InvalidParam);
    HDESK current = GetThreadDesktop(GetCurrentThreadId());
    if (current != nullptr) {
      HDESK dup = nullptr;
      if (DuplicateHandle(GetCurrentProcess(), current, GetCurrentProcess(),
                          reinterpret_cast<LPHANDLE>(&dup), 0, FALSE,
                          DUPLICATE_SAME_ACCESS) != 0) {
        target_desktop.store(dup, std::memory_order_release);
      }
    }
    thread = std::jthread(
        [this](const std::stop_token &st) { this->thread_proc(st); });
    const bool signaled = ready_cv.wait_for(
        lock, std::chrono::seconds(5), [this] { return ready.has_value(); });
    const auto *const w = hwnd.load(std::memory_order_acquire);
    const auto *p = provider.load(std::memory_order_acquire);
    const bool success =
        signaled && ready.value_or(false) && w != nullptr && p != nullptr;
    lock.unlock();
    if (!success) {
      stop_worker();
      return std::unexpected(BackendError::InternalBackendError);
    }
    initialized.test_and_set();
    return {};
  }

  BackendResult<> speak(std::string_view text, bool interrupt) override {
    if (!initialized.test())
      return std::unexpected(BackendError::NotInitialized);
    const HWND w = hwnd.load(std::memory_order_acquire);
    const auto *p = provider.load(std::memory_order_acquire);
    if (w == nullptr || p == nullptr ||
        IsWindow(host.load(std::memory_order_relaxed)) == FALSE)
      return std::unexpected(BackendError::NotInitialized);
    const auto len = simdutf::utf16_length_from_utf8(text.data(), text.size());
    std::wstring wstr;
    wstr.resize(len);
    if (simdutf::convert_valid_utf8_to_utf16(
            text.data(), text.size(),
            reinterpret_cast<char16_t *>(wstr.data())) == 0)
      return std::unexpected(BackendError::InvalidUtf8);
    SpeakCommand command{.text = std::move(wstr), .interrupt = interrupt};
    uia_command_queue.enqueue(command);
    if (!PostMessage(w, WM_UIA_EXECUTE_COMMAND, 0, 0)) {
      const DWORD err = GetLastError();
      if (err == ERROR_INVALID_WINDOW_HANDLE)
        return std::unexpected(BackendError::NotInitialized);
      return std::unexpected(BackendError::InternalBackendError);
    }
    return {};
  }

  BackendResult<> output(std::string_view text, bool interrupt) override {
    return speak(text, interrupt);
  }

  BackendResult<> stop() override {
    if (!initialized.test())
      return std::unexpected(BackendError::NotInitialized);
    const HWND w = hwnd.load(std::memory_order_acquire);
    if (w == nullptr || IsWindow(host.load(std::memory_order_relaxed)) == FALSE)
      return std::unexpected(BackendError::NotInitialized);
    StopCommand cmd{};
    uia_command_queue.enqueue(cmd);
    if (!PostMessage(w, WM_UIA_EXECUTE_COMMAND, 0, 0)) {
      const DWORD err = GetLastError();
      if (err == ERROR_INVALID_WINDOW_HANDLE)
        return std::unexpected(BackendError::NotInitialized);
      return std::unexpected(BackendError::InternalBackendError);
    }
    return {};
  }
};

REGISTER_BACKEND_WITH_ID(UiaBackend, Backends::UIA, "UIA", 97);
#endif