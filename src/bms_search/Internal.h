#pragma once

#include "../BmsMetadataText.h"
#include "../BmsSearchService.h"
#include "../Utils.h"
#include "../archive/ArchiveExtensions.h"
#include "../bms_parser.hpp"
#include "../path.h"
#include "../targets.h"
#include "ArchiveExtraction.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <clocale>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "../../yoga/lib/nlohmann/json.hpp"

#if __has_include(<archive.h>) && __has_include(<archive_entry.h>)
#include <archive.h>
#include <archive_entry.h>
#define ASOBMSHOW_HAS_LIBARCHIVE 1
#else
#define ASOBMSHOW_HAS_LIBARCHIVE 0
#endif

#if !TARGET_OS_ANDROID && __has_include(<iconv.h>)
#include <iconv.h>
#define ASOBMSHOW_HAS_ICONV 1
#else
#define ASOBMSHOW_HAS_ICONV 0
#endif

#if !ASOBMSHOW_HAS_LIBARCHIVE
#include "../../third_party/miniz/miniz.h"
#endif

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
#include "../iOSNatives.hpp"
#else
#include <curl/curl.h>
#endif

namespace asobmshow::bms_search {
using json = nlohmann::json;


struct ParsedUrl {
  std::string scheme;
  std::string host;
  std::string path;
  std::string query;
};

struct DownloadCandidate {
  std::string originalUrl;
  std::string downloadUrl;
  std::string archiveName;
  bool supported = false;
  bool knownUnsupportedArchive = false;
  std::string reason;
};

struct ExtractedLink {
  std::string url;
  std::string label;
};

struct PackageSourceLookupResult {
  std::string sourceName;
  std::string sourceUrl;
  std::optional<DownloadCandidate> candidate;
  std::string errorMessage;
};

using archive_file::archiveExtensionFromName;
using archive_file::isRecognizedArchiveExtension;
using bms_metadata::cleanupDecoratedQueryText;
using bms_metadata::collapseWhitespaceCopy;
using bms_metadata::isLooseQuerySeparator;
using bms_metadata::looksLikeArtistDecoration;
using bms_metadata::looksLikeTitleDecoration;
using bms_metadata::lowerCopy;
using bms_metadata::normalizedHash;
using bms_metadata::normalizedSearchText;
using bms_metadata::splitSearchTokens;
using bms_metadata::stripArtistDecorations;
using bms_metadata::stripBracketedDecorations;
using bms_metadata::stripTitleDecorations;
using bms_metadata::stripTrailingSquareBracketDecorations;
using bms_metadata::trimCopy;

bool hostMatches(const std::string &host, std::string_view domain);
std::string replaceAll(std::string value, std::string_view needle,
                       std::string_view replacement);
std::string htmlDecode(std::string value);
std::string normalizeEmbeddedUrl(std::string value);
std::optional<ParsedUrl> parseUrl(const std::string &url);
bool hasUrlScheme(const std::string &value);
std::string trimUrlForBase(std::string url);
std::string resolveUrl(const std::string &baseUrl, const std::string &link);
std::string queryParam(const ParsedUrl &url, const std::string &name);
std::string urlDecode(const std::string &value, bool plusAsSpace = false);
std::string setQueryParameter(std::string url, const std::string &name,
                              const std::string &value,
                              const std::set<std::string> &removeNames = {});
std::string jsonStringAt(const json &object, const char *key,
                         const std::string &fallback = "");
std::string urlEncode(const std::string &value);
std::string fileNameFromUrl(const std::string &url);
std::string displayFileNameFromUrl(const std::string &url);
std::string stripArchiveExtension(std::string name);
std::string safeStorageKey(const std::string &value, std::size_t maximumBytes = 128);
std::string archiveNameFromUrl(const std::string &url);
std::string preferredArchiveName(const std::string &suggestedArchiveName,
                                 const std::string &displayUrl,
                                 const std::string &downloadUrl,
                                 const std::string &fallbackKey,
                                 const std::string &extension);
std::string storageKeyFromArchiveName(const std::string &archiveName);
std::string collapseWhitespace(const std::string &value);
std::string plainTextFromHtmlFragment(const std::string &html);
std::string archiveNameFromText(const std::string &text);
std::string archiveExtensionFromUrl(const std::string &url);
bool isSupportedArchiveExtension(const std::string &extension);
bool isArchiveContentType(std::string contentType);
bool containsNonAscii(const std::string &value);
bool isMeaningfulSearchToken(const std::string &token);
bool requiresExactTitleTokenMatch(const std::string &normalizedTitle);
bool normalizedHaystackHasExactToken(const std::string &haystack,
                                     const std::string &token);
bool normalizedHaystackMatchesTitle(const std::string &haystack,
                                    const std::string &title);
bool allowsRawSubstringTitleMatch(const std::string &normalizedTitle);
std::string stripArtistAfterSlash(const std::string &artist);
bool titleNeedsExactCandidateMatch(const std::string &title);
void appendUniqueQuery(std::vector<std::string> &queries,
                       const std::string &query);

std::optional<std::string> htmlAttributeValue(const std::string &tag,
                                              const std::string &attribute);
DownloadCandidate classifyLink(const std::string &url);
std::vector<std::string> extractLinks(const std::string &baseUrl,
                                      const std::string &html);
std::vector<ExtractedLink> extractLinkRefs(const std::string &baseUrl,
                                           const std::string &html);

bool safeArchivePath(const std::string &name, std::filesystem::path &outPath);
void writeArchiveEntryDiagnostics(const std::filesystem::path &archivePath,
                                  const std::filesystem::path &outputPath);
bool containsBmsFile(const std::filesystem::path &root);
bool isHexStringOfLength(const std::string &value, size_t length);
std::optional<std::filesystem::path> findMatchingBmsChartByHash(
    const std::filesystem::path &root, const std::string &expectedHash,
    std::string &errorMessage);
std::optional<std::string>
htmlBodyFromDownloadedFile(const std::filesystem::path &path);

bool probeDownloadUrl(const std::string &url, std::string &errorMessage,
                      const std::atomic_bool *cancelled);
std::optional<std::string> fetchUrlText(
    const std::string &url, std::string &errorMessage,
    const std::atomic_bool *cancelled = nullptr,
    size_t maximumResponseBytes = 16ULL * 1024 * 1024);
std::optional<std::string> postUrlText(
    const std::string &url, std::string &errorMessage,
    const std::atomic_bool *cancelled = nullptr,
    size_t maximumResponseBytes = 16ULL * 1024 * 1024);
bool downloadUrlToFile(const std::string &url, const std::filesystem::path &path,
                       std::atomic_bool &cancelled, std::string &errorMessage,
                       BmsSearchDownloadProgressCallback progressCallback,
                       BmsSearchDownloadRetryCallback retryCallback = nullptr,
                       long *httpStatus = nullptr);
std::filesystem::path makeDownloadDirectory(
    const std::filesystem::path &libraryRoot);
bool downloadAndExtractArchive(
    const std::string &downloadUrl, const std::string &displayUrl,
    const std::string &archiveKey, const std::filesystem::path &libraryRoot,
    std::atomic_bool &cancelled,
    BmsSearchDownloadProgressCallback progressCallback,
    const BmsSearchDownloadOptions &options,
    BmsSearchResult &result, const std::string &suggestedArchiveName = "",
    const std::string &storageIdentity = "",
    bool *downloadedArchive = nullptr);
DownloadCandidate packageDownloadCandidate(const std::string &downloadUrl,
                                           const std::string &archiveName,
                                           const std::string &md5);
bool isPixelDrainApiError(const std::string &downloadUrl, long httpStatus);

} // namespace asobmshow::bms_search
