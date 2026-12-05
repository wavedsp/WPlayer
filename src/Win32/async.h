/************************************************************************
 *
 *  WPlayer - Asynchronous operations
 *
 *  FILE:      async.h
 *
 *  PURPOSE:   The C++20 coroutine equivalent of 1.x's async/await on the
 *             WPF dispatcher. A Task runs on the UI thread; co_await
 *             Background(work) runs work on a fresh worker thread (COM
 *             MTA) and resumes the coroutine on the UI thread through a
 *             posted message, so all UI state is only ever touched by the
 *             UI thread, exactly like the original code.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#pragma once

#include <windows.h>
#include <objbase.h>

#include <coroutine>
#include <exception>
#include <functional>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>

namespace wplayer {

namespace Async {
// Posted to the dispatch window; lParam is a heap std::function<void()>.
constexpr UINT RunMessage = WM_APP + 1;
// The window whose procedure calls Run() for RunMessage.
void SetDispatchWindow(HWND window);
// Queues action for the UI thread; dropped if the window is gone.
void Post(std::function<void()> action);
// Runs and frees a posted action.
void Run(LPARAM action);
}

// A lazily started coroutine. Awaiting it runs it to completion (across any
// number of Background steps) and rethrows its exception in the awaiter.
class Task {
public:
  struct promise_type {
    std::coroutine_handle<> continuation;
    std::exception_ptr error;
    bool detached = false;
    Task get_return_object() { return Task(std::coroutine_handle<promise_type>::from_promise(*this)); }
    std::suspend_always initial_suspend() noexcept { return {}; }
    // A detached task does not suspend at the end, so the frame frees itself.
    // Destroying it inside await_suspend is unsafe: MSVC stores the returned
    // handle in the frame after await_suspend's body, a write to freed memory.
    struct Final {
      promise_type* promise;
      bool await_ready() noexcept { return promise->detached; }
      std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type>) noexcept {
        if (promise->continuation) return promise->continuation;
        return std::noop_coroutine();
      }
      void await_resume() noexcept {}
    };
    Final final_suspend() noexcept { return { this }; }
    void return_void() {}
    void unhandled_exception() { error = std::current_exception(); }
  };

  Task() = default;
  explicit Task(std::coroutine_handle<promise_type> coroutine) : handle(coroutine) {}
  Task(Task&& other) noexcept : handle(std::exchange(other.handle, {})) {}
  Task& operator=(Task&& other) noexcept {
    if (this != &other) {
      if (handle) handle.destroy();
      handle = std::exchange(other.handle, {});
    }
    return *this;
  }
  Task(const Task&) = delete;
  Task& operator=(const Task&) = delete;
  ~Task() { if (handle) handle.destroy(); }

  bool await_ready() const noexcept { return !handle; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> awaiting) noexcept {
    handle.promise().continuation = awaiting;
    return handle;
  }
  void await_resume() const {
    if (handle && handle.promise().error) std::rethrow_exception(handle.promise().error);
  }

  // Starts a top-level task that frees itself when done. Exceptions must be
  // handled inside it (see MainWindow::Guard).
  void Detach() {
    if (!handle) return;
    std::coroutine_handle<promise_type> coroutine = std::exchange(handle, {});
    coroutine.promise().detached = true;
    coroutine.resume();
  }

private:
  std::coroutine_handle<promise_type> handle;
};

// co_await Background(work): work() runs on a worker thread; its result or
// exception arrives back on the UI thread.
template <typename Work>
class Background {
  using Result = std::invoke_result_t<Work&>;
  using Stored = std::conditional_t<std::is_void_v<Result>, bool, Result>;
public:
  explicit Background(Work work) : work(std::move(work)) {}
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> coroutine) {
    std::thread([this, coroutine] {
      const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      try {
        if constexpr (std::is_void_v<Result>) {
          work();
          result.emplace(true);
        }
        else {
          result.emplace(work());
        }
      }
      catch (...) {
        error = std::current_exception();
      }
      if (SUCCEEDED(com)) CoUninitialize();
      Async::Post([coroutine] { coroutine.resume(); });
    }).detach();
  }
  Result await_resume() {
    if (error) std::rethrow_exception(error);
    if constexpr (!std::is_void_v<Result>) return std::move(*result);
  }
private:
  Work work;
  std::optional<Stored> result;
  std::exception_ptr error;
};

} // namespace wplayer
