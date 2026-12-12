#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class AudioWrapper;

// Keep the iOS security scope alive until all reads from these paths finish.
struct MusicSelectSoundRoots {
  std::shared_ptr<void> access;
  std::vector<std::filesystem::path> paths;
};

[[nodiscard]] MusicSelectSoundRoots openMusicSelectSoundRoots(
    const std::string &configured, const std::string &bookmark);

[[nodiscard]] std::function<void(const std::filesystem::path &)>
musicSelectSkinSoundPlayback(AudioWrapper &audio);
