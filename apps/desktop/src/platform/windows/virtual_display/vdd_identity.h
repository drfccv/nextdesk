/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-28
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef CROSSDESK_VDD_IDENTITY_H_
#define CROSSDESK_VDD_IDENTITY_H_

#include <Windows.h>

#include <iterator>
#include <string>

#include "display_label.h"

namespace crossdesk {

// Machines frequently carry several indirect displays ("Todesk Virtual Display
// Adapter", "GameViewer Virtual Display Adapter", a user's own IddCx sample).
// Matching a display by the words "virtual display" in its name would retime
// someone else's screen, so identity comes from the device instance hardware ID.
inline bool InstanceHasVddHardwareId(const std::wstring& instance) {
  if (instance.empty()) return false;
  const std::wstring path =
      L"SYSTEM\\CurrentControlSet\\Enum\\" + instance;
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &key) !=
      ERROR_SUCCESS) {
    return false;
  }
  wchar_t buffer[512] = {};
  DWORD size = sizeof(buffer);
  DWORD type = 0;
  const LONG result =
      RegQueryValueExW(key, L"HardwareID", nullptr, &type,
                       reinterpret_cast<LPBYTE>(buffer), &size);
  RegCloseKey(key);
  if (result != ERROR_SUCCESS || (type != REG_MULTI_SZ && type != REG_SZ)) {
    return false;
  }
  const wchar_t* end = buffer + std::size(buffer) - 1;
  buffer[std::size(buffer) - 1] = L'\0';
  for (const wchar_t* id = buffer; id < end && *id; id += wcslen(id) + 1) {
    if (_wcsicmp(id, L"Root\\MttVDD") == 0 || _wcsicmp(id, L"MttVDD") == 0) {
      return true;
    }
    if (type == REG_SZ) break;
  }
  return false;
}

// "\\.\DISPLAY3" -> the adapter instance it belongs to ("ROOT\DISPLAY\0002").
inline std::wstring AdapterInstanceId(const std::wstring& gdi_name) {
  if (gdi_name.empty()) return {};
  for (DWORD index = 0;; ++index) {
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    if (!EnumDisplayDevicesW(nullptr, index, &device, 0)) break;
    if (gdi_name.compare(device.DeviceName) == 0) return device.DeviceID;
  }
  return {};
}

// True only for the bundled Virtual Display Driver, never for another vendor's
// indirect display. The EDID name is accepted as an exact match for the case
// where the node was created outside our installer.
inline bool IsVddDisplayDevice(const std::wstring& gdi_name) {
  if (gdi_name.empty()) return false;
  if (InstanceHasVddHardwareId(AdapterInstanceId(gdi_name))) return true;
  DISPLAY_DEVICEW monitor{};
  monitor.cb = sizeof(monitor);
  if (EnumDisplayDevicesW(gdi_name.c_str(), 0, &monitor,
                          EDD_GET_DEVICE_INTERFACE_NAME)) {
    return wcscmp(monitor.DeviceString, L"VDD by MTT") == 0;
  }
  return false;
}

// Same check by the label the capturer already carries ("VDD by MTT").
inline bool IsVddDisplayLabel(const std::string& label) {
  return label == "VDD by MTT";
}

}  // namespace crossdesk

#endif  // CROSSDESK_VDD_IDENTITY_H_
