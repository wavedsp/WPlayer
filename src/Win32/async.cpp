/************************************************************************
 *
 *  WPlayer - Asynchronous operations
 *
 *  FILE:      async.cpp
 *
 *  PURPOSE:   Marshals actions from worker threads to the UI
 *             thread through the main window's message queue.
 *
 *  Update:    2026.11 Native Win32 port (2.0.0)
 *
 ************************************************************************/

#include "async.h"

#include <atomic>
#include <memory>

namespace wplayer::Async {

namespace {
std::atomic<HWND> dispatchWindow{ nullptr };
}

void SetDispatchWindow(HWND window)
{
  dispatchWindow = window;
}

void Post(std::function<void()> action)
{
  const HWND window = dispatchWindow.load();
  if (!window) return;
  auto* queued = new std::function<void()>(std::move(action));
  const BOOL posted = PostMessageW(window, RunMessage, 0, reinterpret_cast<LPARAM>(queued));
  if (!posted) delete queued;
}

void Run(LPARAM action)
{
  std::unique_ptr<std::function<void()>> queued(reinterpret_cast<std::function<void()>*>(action));
  (*queued)();
}

} // namespace wplayer::Async
