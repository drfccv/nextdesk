/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-25
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _WINDOW_CORNERS_H_
#define _WINDOW_CORNERS_H_

#include <Windows.h>

namespace crossdesk {

// Opaque custom frame and rounded corners for the frameless main window.
// Safe to call repeatedly: the window subclass owns the geometry cache.
void MaintainWindowsWindowFrame(HWND window);

}  // namespace crossdesk

#endif
