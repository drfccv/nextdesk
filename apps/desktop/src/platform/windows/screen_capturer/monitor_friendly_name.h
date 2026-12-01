/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-28
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef CROSSDESK_MONITOR_FRIENDLY_NAME_H_
#define CROSSDESK_MONITOR_FRIENDLY_NAME_H_

#include <Windows.h>

#include <string>
#include <unordered_map>
#include <vector>

#include "display_label.h"

namespace crossdesk {

// Maps "\\.\DISPLAYn" to the name the monitor reports over EDID
// ("DELL U2720Q", "Virtual Display Driver"). The label every backend uses is
// DISPLAYn, which tells a user nothing, so the UI shows this instead when the
// panel exposes one.
inline std::unordered_map<std::string, std::string> QueryMonitorFriendlyNames() {
  std::unordered_map<std::string, std::string> names;
  UINT32 path_count = 0;
  UINT32 mode_count = 0;
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                  &mode_count) != ERROR_SUCCESS) {
    return names;
  }
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(),
                         &mode_count, modes.data(), nullptr) != ERROR_SUCCESS) {
    return names;
  }
  paths.resize(path_count);
  for (const auto& path : paths) {
    if (path.targetInfo.targetAvailable == FALSE) continue;
    DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
    source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    source.header.size = sizeof(source);
    source.header.adapterId = path.sourceInfo.adapterId;
    source.header.id = path.sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;
    DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
    target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    target.header.size = sizeof(target);
    target.header.adapterId = path.targetInfo.adapterId;
    target.header.id = path.targetInfo.id;
    if (DisplayConfigGetDeviceInfo(&target.header) != ERROR_SUCCESS) continue;
    if (target.monitorFriendlyDeviceName[0] == L'\0') continue;
    const std::string label = GetDisplayLabel(source.viewGdiDeviceName);
    if (label.empty()) continue;
    names[label] = WideToUtf8(target.monitorFriendlyDeviceName);
  }
  return names;
}

}  // namespace crossdesk

#endif  // CROSSDESK_MONITOR_FRIENDLY_NAME_H_
