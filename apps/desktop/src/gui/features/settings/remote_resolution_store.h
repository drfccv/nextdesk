/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-11
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _REMOTE_RESOLUTION_STORE_H_
#define _REMOTE_RESOLUTION_STORE_H_

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>

#include <remote_action.h>

namespace crossdesk {

class RemoteResolutionStore {
public:
  bool Load(const std::filesystem::path &path);
  std::vector<DisplayResolutionPreference> Get(const std::string &device) const;
  bool Remember(const std::string &device,
                const DisplayResolutionPreference &preference);

  std::optional<VideoSettings> GetVideoSettings(const std::string &device) const;
  bool RememberVideoSettings(const std::string &device, const VideoSettings &settings);

private:
  using Resolutions = std::map<std::string, std::vector<DisplayResolutionPreference>>;
  using VideoPreferences = std::map<std::string, VideoSettings>;
  bool Write(const Resolutions &devices, const VideoPreferences &video_preferences) const;
  mutable std::mutex mutex_;
  std::filesystem::path path_;
  Resolutions devices_;
  VideoPreferences video_preferences_;
};

} // namespace crossdesk

#endif
