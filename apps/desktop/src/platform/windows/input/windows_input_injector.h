/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-19
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _WINDOWS_INPUT_INJECTOR_H_
#define _WINDOWS_INPUT_INJECTOR_H_

#include <Windows.h>

#include <functional>

namespace crossdesk {

// Opt in only on the remote input worker. UI/hook callers keep using the
// fallback worker. Desktop attachment is still checked for each injection.
class ScopedUserDesktopInputThread {
 public:
  ScopedUserDesktopInputThread() { ++depth_; }
  ~ScopedUserDesktopInputThread() { --depth_; }
  ScopedUserDesktopInputThread(const ScopedUserDesktopInputThread&) = delete;
  ScopedUserDesktopInputThread& operator=(const ScopedUserDesktopInputThread&) =
      delete;
  static bool IsCurrent() { return depth_ != 0; }
 private:
  inline static thread_local unsigned depth_ = 0;
};

// Executes directly on an opted-in worker, or on the fallback input worker,
// attached to this process's current user input desktop. Returns a SendInput
// count and preserves the failure code in the calling thread's last-error value.
UINT SendInputOnUserDesktop(const INPUT& input);

// Synchronously injects one ordered batch. The caller owns the buffer until
// this function returns, including while the worker is using it.
UINT SendInputOnUserDesktop(INPUT* inputs, UINT count);

// Runs an arbitrary injection callable with the same desktop binding policy as
// SendInputOnUserDesktop: directly on an opted-in worker, otherwise on the
// fallback worker, always attached to the interactive "Default" desktop of this
// session. |inject| returns the number of injected units (contacts, packets);
// zero means failure and GetLastError() is read immediately after it returns.
// Needed because InjectTouchInput takes POINTER_TOUCH_INFO rather than INPUT and
// cannot be routed through SendInput.
UINT RunInjectionOnUserDesktop(const std::function<UINT()>& inject);

}  // namespace crossdesk

#endif
