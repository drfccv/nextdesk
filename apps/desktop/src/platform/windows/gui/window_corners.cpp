/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-25
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "window_corners.h"

#include <commctrl.h>

#include <algorithm>
#include <cmath>

namespace crossdesk {
namespace {

// Documented in dwmapi.h from the Windows 11 SDK; declared locally so the
// build keeps working with older SDK headers.
constexpr DWORD kDwmWindowCornerPreference = 33;
constexpr DWORD kDwmRound = 2;

constexpr UINT_PTR kFrameSubclassId = 2;
constexpr float kCornerRadius = 16.0f;

using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);

struct FrameState {
  bool dwm_ready = false;
  int width = 0;
  int height = 0;
};

void ApplyRoundedRegion(HWND window, FrameState& state) {
  RECT rect{};
  if (!GetWindowRect(window, &rect)) {
    return;
  }
  const int width = rect.right - rect.left;
  const int height = rect.bottom - rect.top;
  if (width <= 0 || height <= 0) {
    return;
  }
  if (width == state.width && height == state.height) {
    return;
  }
  const UINT dpi = GetDpiForWindow(window);
  const float scale = dpi ? dpi / 96.0f : 1.0f;
  const int radius =
      std::max(1, static_cast<int>(std::lround(kCornerRadius * scale)));
  HRGN region =
      CreateRoundRectRgn(0, 0, width + 1, height + 1, radius * 2, radius * 2);
  if (region && SetWindowRgn(window, region, TRUE)) {
    state.width = width;
    state.height = height;
  } else if (region) {
    DeleteObject(region);
  }
}

void ApplyDwmFrame(HWND window, FrameState& state) {
  if (state.dwm_ready) {
    return;
  }
  const HMODULE dwmapi = LoadLibraryW(L"dwmapi.dll");
  if (!dwmapi) {
    return;
  }
  if (const auto set_attribute = reinterpret_cast<DwmSetWindowAttributeFn>(
          GetProcAddress(dwmapi, "DwmSetWindowAttribute"))) {
    DWORD preference = kDwmRound;
    set_attribute(window, kDwmWindowCornerPreference, &preference,
                  sizeof(preference));
  }
  // Leave the client entirely opaque. Extending any glass margins lets DWM
  // compose native frame pixels over Slint's custom title bar on deactivation.
  FreeLibrary(dwmapi);
  state.dwm_ready = true;
}

LRESULT CALLBACK FrameSubclassProc(HWND window, UINT message, WPARAM wparam,
                                   LPARAM lparam, UINT_PTR subclass_id,
                                   DWORD_PTR reference_data) {
  auto* state = reinterpret_cast<FrameState*>(reference_data);
  switch (message) {
    case WM_NCACTIVATE:
      // Update the native activation state without repainting a system caption
      // over the client-drawn title bar. Keep the backend in the message chain.
      return DefSubclassProc(window, message, wparam, -1);
    case WM_SIZE:
      if (state) {
        // A resize installs a new window region; force the geometry refresh.
        state->width = 0;
        state->height = 0;
      }
      break;
    case WM_NCDESTROY: {
      const LRESULT result = DefSubclassProc(window, message, wparam, lparam);
      RemoveWindowSubclass(window, FrameSubclassProc, subclass_id);
      delete state;
      return result;
    }
    default:
      break;
  }
  return DefSubclassProc(window, message, wparam, lparam);
}

FrameState* StateFor(HWND window) {
  DWORD_PTR existing = 0;
  if (GetWindowSubclass(window, FrameSubclassProc, kFrameSubclassId, &existing)) {
    return reinterpret_cast<FrameState*>(existing);
  }
  auto* state = new FrameState();
  if (SetWindowSubclass(window, FrameSubclassProc, kFrameSubclassId,
                        reinterpret_cast<DWORD_PTR>(state))) {
    return state;
  }
  delete state;
  return nullptr;
}

}  // namespace

void MaintainWindowsWindowFrame(HWND window) {
  if (!window) {
    return;
  }
  FrameState* state = StateFor(window);
  if (!state) {
    return;
  }
  ApplyDwmFrame(window, *state);
  ApplyRoundedRegion(window, *state);
}

}  // namespace crossdesk
