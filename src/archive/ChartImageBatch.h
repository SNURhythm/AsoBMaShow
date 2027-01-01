#pragma once

#include "../ArchiveFile.h"
#include <map>

namespace archive_file {

// A completed batch records all attempts, including missing optional images.
// Image carries the skin's reference and encoded bytes without coupling the
// archive reader to the gameplay skin implementation.
template <class Image>
bool readChartImageBatch(const std::map<int, std::filesystem::path> &paths,
                         std::vector<Image> &out, std::size_t maximumBytes,
                         std::stop_token stop) {
  using Path = std::filesystem::path;
  struct Requests {
    std::vector<Path> paths;
    std::vector<int> references;
  };
  std::map<Path, Requests> archives;
  const auto checkpoint = [&] { return !stop.stop_requested(); };
  const auto readOne = [&](int reference, const Path &path) {
    std::vector<unsigned char> bytes;
    if (readFileBounded(path, bytes, maximumBytes, nullptr, stop))
      out.push_back({.reference = reference, .bytes = std::move(bytes)});
  };
  for (const auto &[reference, path] : paths) {
    if (!checkpoint()) return false;
    Path archive, inner;
    if (splitVirtualPath(path, archive, inner)) {
      auto &requests = archives[archive];
      requests.paths.push_back(inner);
      requests.references.push_back(reference);
    } else {
      readOne(reference, path);
    }
  }
  for (const auto &[archive, requests] : archives) {
    if (!checkpoint()) return false;
    std::vector<std::optional<Path>> resolved;
    if (!resolveArchiveEntriesWithExtensions(archive, requests.paths, {}, resolved, nullptr, checkpoint))
      continue;
    std::map<Path, std::vector<int>> remaining;
    std::vector<Path> targets;
    for (std::size_t i = 0; i < resolved.size(); ++i) {
      if (!resolved[i]) continue;
      auto &references = remaining[*resolved[i]];
      if (references.empty()) targets.push_back(*resolved[i]);
      references.push_back(requests.references[i]);
    }
    if (targets.empty()) continue;
    const bool complete = readArchiveEntriesStreamingBounded(archive, targets, [&](FileData &&file) {
      if (!checkpoint()) return false;
      auto references = remaining.extract(file.path);
      if (references) {
        const auto &ids = references.mapped();
        for (const auto id : ids)
          out.push_back({.reference = id, .bytes = id == ids.back() ? std::move(file.bytes) : file.bytes});
      }
      return true;
    }, maximumBytes, nullptr, checkpoint);
    // A corrupt or over-limit member may abort the batch before its siblings.
    // Only retry resolved, undelivered targets, retaining the per-file cap.
    if (!complete) {
      for (const auto &[inner, references] : remaining) {
        for (const auto reference : references) {
          if (!checkpoint()) return false;
          readOne(reference, makeVirtualPath(archive, inner));
        }
      }
    }
  }
  return checkpoint();
}

} // namespace archive_file
