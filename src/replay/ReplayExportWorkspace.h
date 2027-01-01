#pragma once

#include "../AtomicFile.h"
#include "../Uuid.h"

#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <share.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace replay_video_export {

// Each export owns a private scratch directory. A locked marker distinguishes
// a running export from one interrupted by process termination.
class ExportWorkspace {
public:
  ExportWorkspace() = default;
  ExportWorkspace(const ExportWorkspace &) = delete;
  ExportWorkspace &operator=(const ExportWorkspace &) = delete;
  ~ExportWorkspace() { cleanup(); }

  bool begin(const std::filesystem::path &cache,
             const std::filesystem::path &destination,
             const std::string &baseName, std::string &error) {
    namespace fs = std::filesystem;
    if (cache.empty() || destination.empty() || !directory_.empty()) {
      error = "Replay export cache is unavailable";
      return false;
    }
    const auto root = cache / "AsoBMaShowVideoExport";
    std::error_code ec;
    if (!createDirectory(root, false)) {
      error = "Cannot access the replay export cache";
      return false;
    }
    for (fs::directory_iterator it(root, ec), end; !ec && it != end;
         it.increment(ec)) {
      const auto &path = it->path();
      if (!uuid::isCanonicalLowerV4(path.filename().string()) ||
          !privateDirectory(path)) continue;
      ExportWorkspace abandoned;
      if (abandoned.lock(path, false)) abandoned.directory_ = path;
    }

    const auto job = root / uuid::generateV4();
    if (!createDirectory(job, true)) {
      error = "Cannot create a new replay export directory";
      return false;
    }
    directory_ = job;
    if (!lock(job, true)) {
      error = "Cannot reserve the replay export directory";
      return false;
    }

    // The exclusive log creation also reserves this name for concurrent
    // exports. An old MP4 may survive with no corresponding log.
    auto operations = atomic_file::defaultOperations();
    for (unsigned int index = 0; index < 1024; ++index) {
      const auto name = index ? baseName + "_" + std::to_string(index) : baseName;
      const auto movie = destination / (name + ".mp4");
      const auto log = destination / (name + ".log");
      if (fs::symlink_status(movie, ec).type() != fs::file_type::not_found) {
        if (ec) break;
        continue;
      }
      std::string diagnostic;
      if (operations.writeAndSync(log, {}, diagnostic)) {
        output_ = movie;
        log_ = log;
        return true;
      }
      if (!fs::exists(fs::symlink_status(log, ec)) || ec) break;
    }
    error = "Cannot reserve a new replay export name";
    return false;
  }

  [[nodiscard]] const auto &directory() const { return directory_; }
  [[nodiscard]] const auto &logPath() const { return log_; }
  [[nodiscard]] const auto &outputPath() const { return output_; }
  [[nodiscard]] auto moviePath() const { return directory_ / "video.mp4"; }

  bool publish(std::string &error) {
    namespace fs = std::filesystem;
    removeAudio();
    const auto movie = moviePath();
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(movie, ec))) {
      error = "The exported replay movie is unavailable";
      return false;
    }
    // Publishing a link is constant-space. Cache and Documents can also be
    // different filesystems, particularly on Android. Never replace a file.
    fs::create_hard_link(movie, output_, ec);
    if (!ec) return true;
    if (ec != std::errc::file_exists &&
        fs::copy_file(movie, output_, fs::copy_options::none, ec)) return true;
    error = "Cannot publish the replay movie (" + ec.message() + ")";
    return false;
  }

private:
  std::filesystem::path directory_, output_, log_;
  std::unique_ptr<std::FILE, decltype(&std::fclose)> marker_{nullptr, &std::fclose};

  static bool createDirectory(const std::filesystem::path &path, bool exclusive) {
#ifdef _WIN32
    std::error_code ec;
    const bool created = std::filesystem::create_directory(path, ec);
    if (ec || (exclusive && !created)) return false;
#else
    if (::mkdir(path.c_str(), 0700) != 0 && (exclusive || errno != EEXIST))
      return false;
#endif
    return privateDirectory(path);
  }

  static bool privateDirectory(const std::filesystem::path &path) {
#ifdef _WIN32
    std::error_code ec;
    return std::filesystem::is_directory(std::filesystem::symlink_status(path, ec));
#else
    struct stat info{};
    return ::lstat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode) &&
           info.st_uid == ::geteuid() && (info.st_mode & 0077) == 0;
#endif
  }

  bool lock(const std::filesystem::path &job, bool creating) {
    const auto path = job / ".export";
    const auto token = job.filename().string();
#ifdef _WIN32
    std::error_code ec;
    if (!creating &&
        !std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec)))
      return false;
    marker_.reset(_wfsopen(path.c_str(), creating ? L"wbx" : L"rb", _SH_DENYRW));
#else
    const int fd = ::open(path.c_str(), O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK |
                          (creating ? O_CREAT | O_EXCL | O_WRONLY : O_RDONLY), 0600);
    if (fd < 0) return false;
    struct stat info{};
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_uid != ::geteuid() || info.st_nlink != 1 ||
        ::flock(fd, LOCK_EX | LOCK_NB) != 0) {
      ::close(fd);
      return false;
    }
    marker_.reset(::fdopen(fd, creating ? "wb" : "rb"));
    if (!marker_) ::close(fd);
#endif
    if (!marker_) return false;
    if (creating) {
      return std::fwrite(token.data(), 1, token.size(), marker_.get()) ==
                 token.size() && std::fflush(marker_.get()) == 0;
    }
    std::string saved(token.size(), '\0');
    return std::fread(saved.data(), 1, saved.size(), marker_.get()) ==
               saved.size() && saved == token && std::fgetc(marker_.get()) == EOF &&
           std::feof(marker_.get());
  }

  void removeAudio() const {
    std::error_code ec;
    for (const char *name : {"stage.wav", "audio.wav", "audio_video.wav"}) {
      std::filesystem::remove(directory_ / name, ec);
    }
  }

  void cleanup() noexcept {
    if (directory_.empty()) return;
    try {
      std::error_code ec;
      if (marker_ && privateDirectory(directory_)) {
        removeAudio();
        std::filesystem::remove(moviePath(), ec);
        marker_.reset();
        std::filesystem::remove(directory_ / ".export", ec);
      }
      // Any unrecognized files remain untouched.
      std::filesystem::remove(directory_, ec);
    } catch (...) {
      // Never obscure an export failure while releasing its scratch files.
    }
  }
};

} // namespace replay_video_export
