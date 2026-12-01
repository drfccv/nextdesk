/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-28
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef CROSSDESK_VDD_CLIENT_H_
#define CROSSDESK_VDD_CLIENT_H_

#include <Windows.h>

#include <string>
#include <vector>

namespace crossdesk {

// One mode advertised to Windows. |refresh| is fractional because the driver
// accepts values such as 119.88.
struct VddMode {
  int width = 0;
  int height = 0;
  double refresh = 60.0;
};

// What the driver should create on its next start.
struct VddConfig {
  int monitor_count = 1;
  std::string gpu_friendly_name = "default";
  // Rates every listed resolution offers.
  std::vector<double> global_refresh_rates{60.0};
  std::vector<VddMode> resolutions;
};

// Client for the Virtual Display Driver. The driver runs in its own package and
// reads vdd_settings.xml when its device node starts. NextDesk only enables
// the node while it needs an on-demand display.
//
// The element names below follow the driver's own settings file; unknown
// sections already present in the user's file are preserved.
class VddClient {
 public:
  // True when the driver's device node exists, including when disabled.
  static bool Available();

  // Configured count while the PnP node is started, otherwise zero.
  static int ConfiguredMonitorCount();

  // Rewrites the monitor/refresh/resolution sections and enables or restarts the device so
  // the driver picks them up. Blocks until the restart is issued.
  static bool Configure(const VddConfig& config, std::string* error);

  // Disables the device to remove its outputs and saves count zero.
  static bool RemoveMonitors(std::string* error);

  // Applies |mode| to one GDI device as a temporary desktop mode.
  static bool ApplyMode(const std::wstring& device, VddMode mode,
                        std::string* error);

  // Attached VDD GDI device names ("\\\\.\\DISPLAY23") in enumeration order, used
  // to tell which device the driver just attached.
  static std::vector<std::wstring> DisplayDeviceNames();

  // Settings file the driver reads. The first existing candidate wins; when
  // none exists the documented default is returned so it can be created.
  static std::wstring SettingsPath();
};

}  // namespace crossdesk

#endif  // CROSSDESK_VDD_CLIENT_H_
