#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace scratchless_tables {

inline bool canAppend(const std::vector<std::string> &urls, const std::string &url) {
  return !url.empty() && url.size() <= 4096 && urls.size() < 256 &&
         std::ranges::find(urls, url) == urls.end();
}

inline bool toggle(std::vector<std::string> &urls, const std::string &url) {
  if (const auto it = std::ranges::find(urls, url); it != urls.end()) {
    urls.erase(it);
    return true;
  }
  if (!canAppend(urls, url)) return false;
  urls.push_back(url);
  return true;
}

} // namespace scratchless_tables
