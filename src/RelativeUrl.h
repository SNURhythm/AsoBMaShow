#pragma once

#include <cctype>
#include <string>
#include <string_view>

namespace asobmshow::url {

inline bool hasScheme(std::string_view value) {
  const auto colon = value.find_first_of(":/?#");
  if (colon == value.npos || colon == 0 || value[colon] != ':' ||
      !std::isalpha(static_cast<unsigned char>(value.front()))) {
    return false;
  }
  for (std::size_t i = 1; i < colon; ++i) {
    const auto c = static_cast<unsigned char>(value[i]);
    if (!std::isalnum(c) && c != '+' && c != '-' && c != '.') return false;
  }
  return true;
}

// Resolve a reference against a hierarchical URL. Callers decide which
// schemes and origins are allowed before using the result.
inline std::string resolveUrl(std::string_view base, std::string_view link) {
  if (hasScheme(link)) return std::string(link);
  const auto withoutFragment = base.substr(0, base.find('#'));
  const auto cleanBase = withoutFragment.substr(0, withoutFragment.find('?'));
  const auto scheme = cleanBase.find("://");
  if (scheme == cleanBase.npos) return std::string(link);
  const auto origin = cleanBase.substr(0, cleanBase.find('/', scheme + 3));
  if (origin.size() == scheme + 3) return {};
  if (link.starts_with("//")) {
    return std::string(cleanBase.substr(0, scheme + 1)).append(link);
  }
  if (link.empty() || link.starts_with('#')) {
    return std::string(withoutFragment).append(link);
  }
  if (link.starts_with('?')) return std::string(cleanBase).append(link);
  if (link.starts_with('/')) return std::string(origin).append(link);

  // Keep the suffix byte-for-byte, including nested URLs and signed values.
  const auto path = link.substr(0, link.find_first_of("?#"));
  std::string result(origin);
  result += '/';
  const auto rootSize = result.size();
  const auto appendPath = [&](std::string_view remaining) {
    while (!remaining.empty()) {
      const auto slash = remaining.find('/');
      const auto segment = remaining.substr(0, slash);
      if (segment == "..") {
        // Every preceding segment ends in a slash. Stop at the origin.
        if (result.size() > rootSize) {
          result.resize(result.rfind('/', result.size() - 2) + 1);
        }
      } else if (segment != ".") {
        result.append(segment);
        if (slash != remaining.npos) result += '/';
      }
      if (slash == remaining.npos) break;
      remaining.remove_prefix(slash + 1);
    }
  };
  const auto basePath = cleanBase.substr(origin.size());
  if (!basePath.empty()) {
    appendPath(basePath.substr(1, basePath.rfind('/')));
  }
  appendPath(path);
  result.append(link.substr(path.size()));
  return result;
}

} // namespace asobmshow::url
