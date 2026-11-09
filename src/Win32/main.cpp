/************************************************************************
 *
 *  WPlayer - Entry point
 *
 *  FILE:      main.cpp
 *
 *  PURPOSE:   1.x App.OnStartup and SingleInstance: one WPlayer per user
 *             and session. A second start brings the running window
 *             forward and exits; the first opens the library in
 *             %USERPROFILE%\.wplayer and runs the message loop.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "graphics.h"
#include "mainwindow.h"
#include "util.h"

#include <commctrl.h>
#include <objbase.h>
#include <sddl.h>

#include <thread>

using namespace wplayer;

namespace {

// ===================== Single instance =======================

// The 1.x name, so 1.x and 2.0 also exclude each other.
std::wstring InstanceName()
{
  std::wstring sid;
  HANDLE token = nullptr;
  const BOOL opened = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
  if (opened) {
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    const BOOL read = size > 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &size);
    wchar_t* text = nullptr;
    const BOOL converted = read && ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &text);
    if (converted) {
      sid = text;
      LocalFree(text);
    }
    CloseHandle(token);
  }
  if (sid.empty()) throw AppError(L"The current Windows user could not be identified. " + SystemMessage(GetLastError()));
  return L"Local\\WaveDsp.WPlayer." + sid;
}

/*****************************************************************************
 * SingleInstance
 *
 * The 1.x protocol: a named mutex marks the primary instance and an
 * auto-reset event asks it to come forward. An abandoned mutex (a crashed
 * primary) still makes this instance primary.
 *
 *****************************************************************************/
class SingleInstance {
public:
  SingleInstance()
  {
    const std::wstring name = InstanceName();
    activation = CreateEventW(nullptr, FALSE, FALSE, (name + L".Activate").c_str());
    if (!activation) throw AppError(L"WPlayer could not create its activation event. " + SystemMessage(GetLastError()));
    mutex = CreateMutexW(nullptr, FALSE, name.c_str());
    if (!mutex) throw AppError(L"WPlayer could not create its instance lock. " + SystemMessage(GetLastError()));
    const DWORD wait = WaitForSingleObject(mutex, 0);
    primary = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
  }

  ~SingleInstance()
  {
    if (stop) SetEvent(stop);
    if (listener.joinable()) listener.join();
    if (stop) CloseHandle(stop);
    if (primary) ReleaseMutex(mutex);
    CloseHandle(mutex);
    CloseHandle(activation);
  }

  SingleInstance(const SingleInstance&) = delete;
  SingleInstance& operator=(const SingleInstance&) = delete;

  bool IsPrimary() const { return primary; }

  void ActivateExisting() const
  {
    // The primary may only take the foreground if this starting process allows it.
    AllowSetForegroundWindow(ASFW_ANY);
    SetEvent(activation);
  }

  void Listen(MainWindow& window)
  {
    stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop) throw AppError(L"WPlayer could not create its activation listener. " + SystemMessage(GetLastError()));
    listener = std::thread([this, &window] {
      const HANDLE handles[2] = { stop, activation };
      while (true) {
        const DWORD signalled = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (signalled != WAIT_OBJECT_0 + 1) break;
        Async::Post([&window] { window.Activate(); });
      }
    });
  }

private:
  HANDLE mutex = nullptr;
  HANDLE activation = nullptr;
  HANDLE stop = nullptr;
  std::thread listener;
  bool primary = false;
};

void ShowStartupError(const std::wstring& message)
{
  const std::wstring text = L"WPlayer could not open its library.\n\n" + message;
  MessageBoxW(nullptr, text.c_str(), L"WPlayer", MB_OK | MB_ICONERROR);
}

/*****************************************************************************
 * RunMessageLoop
 *
 * Window-wide shortcuts are resolved before TranslateMessage so that Alt,
 * F10 and Space never reach the focused painted control first.
 *
 *****************************************************************************/
int RunMessageLoop(MainWindow& window)
{
  MSG message{};
  while (true) {
    const BOOL got = GetMessageW(&message, nullptr, 0, 0);
    if (got <= 0) break;
    const std::optional<KeyCommand> key = window.KeyFor(message);
    window.ObserveKey(message);
    if (key) {
      window.Run(*key);
      continue;
    }
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return static_cast<int>(message.wParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
  std::thread warm([] { Gfx::WarmUp(); });
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  INITCOMMONCONTROLSEX common{ sizeof(common), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
  InitCommonControlsEx(&common);
  int exitCode = 0;
  try {
    SingleInstance instance;
    if (!instance.IsPrimary()) {
      instance.ActivateExisting();
    }
    else {
      LibraryStore store(LibraryStore::DefaultRoot());
      MainWindow window(store);
      window.Create();
      instance.Listen(window);
      exitCode = RunMessageLoop(window);
    }
  }
  catch (const AppError& failure) {
    ShowStartupError(failure.Message());
    exitCode = 1;
  }
  catch (const std::exception& failure) {
    ShowStartupError(Widen(failure.what()));
    exitCode = 1;
  }
  warm.join();
  if (SUCCEEDED(com)) CoUninitialize();
  return exitCode;
}
