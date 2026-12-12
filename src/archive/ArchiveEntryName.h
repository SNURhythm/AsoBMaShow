#pragma once

#include "../RAII.h"
#include "../targets.h"
#include "../text/Utf8.h"

#include <archive_entry.h>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#if !TARGET_OS_ANDROID && __has_include(<iconv.h>)
#include <iconv.h>
#endif

namespace archive_file::entry_name {

// ZIP matching may reject an otherwise decodable spelling as unsafe. Let it
// try the remaining aliases in the same order as libarchive's raw fallback.
template <typename Accept>
bool tryLegacyNames(std::string_view raw, Accept accept) {
#if !TARGET_OS_ANDROID && __has_include(<iconv.h>)
  if (raw.size() > std::string{}.max_size() / 4) return false;
  for (const char *encoding : {"CP932", "SHIFT_JIS", "SHIFT-JIS", "SJIS"}) {
    const auto converter = iconv_open("UTF-8", encoding);
    if (converter == reinterpret_cast<iconv_t>(-1)) continue;
    auto close = makeScopeExit([&] { iconv_close(converter); });

    // One Unicode scalar per byte bounds every supported source encoding.
    std::string output(raw.size() * 4, '\0');
    char *input = const_cast<char *>(raw.data());
    char *next = output.data();
    auto remaining = raw.size();
    auto available = output.size();
    if (iconv(converter, &input, &remaining, &next, &available) ==
            static_cast<std::size_t>(-1) || remaining != 0) continue;
    output.resize(output.size() - available);
    if (asobmashow::text::validUtf8(output) && accept(std::move(output))) return true;
  }
#else
  (void)raw;
  (void)accept;
#endif
  return false;
}

template <typename ConvertWide>
std::string pathnameUtf8(archive_entry *entry, ConvertWide convertWide) {
  if (!entry) return {};
  if (const auto *name = archive_entry_pathname_utf8(entry); name && *name) return name;
  if (const auto *name = archive_entry_pathname_w(entry); name && *name) return convertWide(name);

  const char *name = archive_entry_pathname(entry);
  if (!name || !*name) return {};
  std::string raw(name);
  if (!asobmashow::text::validUtf8(raw)) {
    tryLegacyNames(raw, [&](std::string decoded) {
      raw = std::move(decoded);
      return true;
    });
  }
  return raw;
}

} // namespace archive_file::entry_name
