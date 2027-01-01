#pragma once

#include <array>
#include <string>
#include <string_view>

namespace asobmshow::chart_sql {

inline constexpr const char *kChartMetaTable = "chart_meta";
inline constexpr const char *kMaxSqlIntegerText = "9223372036854775807";
inline constexpr std::string_view kStoredDocumentsBmsPrefix = "Documents/BMS/";
inline constexpr const char *kChartMetaSelectColumns =
    "cm.path,"
    "cm.md5,"
    "cm.sha256,"
    "cm.title,"
    "cm.subtitle,"
    "cm.genre,"
    "cm.artist,"
    "cm.sub_artist,"
    "cm.folder,"
    "cm.stage_file,"
    "cm.banner,"
    "cm.back_bmp,"
    "cm.preview,"
    "cm.level,"
    "cm.difficulty,"
    "cm.total,"
    "cm.has_total,"
    "cm.bpm,"
    "cm.max_bpm,"
    "cm.min_bpm,"
    "cm.length,"
    "cm.rank,"
    "cm.player,"
    "cm.keys,"
    "cm.total_notes,"
    "cm.total_long_notes,"
    "cm.total_scratch_notes,"
    "cm.total_backspin_notes,"
    "cm.ln_mode,"
    "cm.has_document,"
    "cm.has_bpm_stop,"
    "cm.has_scroll_change,"
    "cm.add_date,"
    "cm.total_landmine_notes,"
    "cm.has_random_sequence,"
    "cm.most_prevalent_bpm,"
    "cm.has_bga,"
    "cm.rank_type,cm.total_is_relative,cm.bmson_mode_hint";
inline constexpr int kChartMetaColumnCount = 40;

inline std::string chartSourcePriorityExpr(std::string_view alias) {
  const std::string aliasText(alias);
  return "COALESCE(" + aliasText + ".source_priority, 3)";
}

inline std::string chartSourceArchiveSizeExpr(std::string_view alias) {
  const std::string aliasText(alias);
  return "COALESCE(" + aliasText + ".source_archive_size, " +
         kMaxSqlIntegerText + ")";
}

inline std::string chartSourceOrderBy(std::string_view alias) {
  const std::string aliasText(alias);
  return chartSourcePriorityExpr(aliasText) + ", " +
         chartSourceArchiveSizeExpr(aliasText) + ", " + aliasText + ".path";
}

inline std::string chartArtworkOrderBy(std::string_view alias) {
  const std::string aliasText(alias);
  return "CASE WHEN NULLIF(TRIM(" + aliasText +
         ".stage_file), '') IS NOT NULL THEN 0 WHEN NULLIF(TRIM(" +
         aliasText + ".banner), '') IS NOT NULL THEN 1 ELSE 2 END";
}

// Match normalizedHash on imported text. SQLite's default trim only removes
// spaces, leaving tabs and line endings in otherwise identical chart IDs.
inline std::string trimmedSqlText(std::string_view expression) {
  return "trim(" + std::string(expression) + ", char(9,10,11,12,13,32))";
}

inline std::string normalizedSqlHash(std::string_view expression) {
  return "lower(" + trimmedSqlText(expression) + ")";
}

inline std::string sqlTextHasValue(std::string_view expression) {
  return "NULLIF(" + trimmedSqlText(expression) + ", '') IS NOT NULL";
}

inline std::string legacyBmsRelativePathExpr(std::string_view expression) {
  const std::string text(expression);
  return "CASE WHEN " + text + " LIKE '" +
         std::string(kStoredDocumentsBmsPrefix) + "%' THEN substr(" + text +
         ", length('" + std::string(kStoredDocumentsBmsPrefix) +
         "') + 1) ELSE " + text + " END";
}

inline std::string storedOrLegacyBmsPathMatchCondition(
    std::string_view storedPathExpression,
    std::string_view chartPathExpression) {
  const std::string storedPath(storedPathExpression);
  const std::string chartPath(chartPathExpression);
  const std::string prefix = "'" + std::string(kStoredDocumentsBmsPrefix) + "'";
  // Derive both spellings from the outer row so SQLite can seek by chart
  // path. The old prefix comparison was case sensitive, unlike LIKE.
  return storedPath + " != '' AND " + chartPath + " != '' AND " + chartPath +
         " IN (" + storedPath + ", " + prefix + " || " + storedPath +
         ", CASE WHEN instr(" + storedPath + ", " + prefix + ") = 1 THEN substr(" +
         storedPath + ", length(" + prefix + ") + 1) ELSE " + storedPath + " END)";
}

// Use the strongest comparable identity. A path is authoritative only for
// a legacy favorite that never had either hash. Keep the probed side indexed.
inline std::array<std::string, 3> chartFavoriteMatches(
    const std::string &path, const std::string &sha256, const std::string &md5,
    bool probeCharts) {
  return {
      "cf.chart_sha256 != '' AND " + sha256 + " = cf.chart_sha256",
      "cf.chart_md5 != '' AND " + md5 + " = cf.chart_md5 AND "
      "(cf.chart_sha256 = '' OR " + sha256 + " = '')",
      "cf.chart_sha256 = '' AND cf.chart_md5 = '' AND " +
          (probeCharts ? storedOrLegacyBmsPathMatchCondition("cf.chart_path", path)
                       : storedOrLegacyBmsPathMatchCondition(path, "cf.chart_path"))};
}

inline std::string chartFavoriteIndexedPredicate(const char *chartAlias) {
  const std::string alias(chartAlias);
  const auto matches = chartFavoriteMatches(
      alias + ".path", alias + ".sha256", alias + ".md5", false);
  std::string query = "(";
  for (const auto &match : matches) {
    if (query.size() > 1) query += " OR ";
    query += "EXISTS (SELECT 1 FROM chart_favorites cf WHERE " + match + ")";
  }
  return query + ")";
}

inline std::string favoriteChartPathPredicate() {
  const auto matches = chartFavoriteMatches("cm.path", "cm.sha256", "cm.md5", true);
  std::string query = "cm.path IN (";
  for (std::size_t index = 0; index < matches.size(); ++index) {
    if (index) query += " UNION ALL ";
    query += "SELECT cm.path FROM chart_favorites cf CROSS JOIN chart_meta cm "
             "WHERE " + matches[index];
  }
  return query + ")";
}

inline std::string boundNormalizedHashMatchCondition(
    std::string_view storedHashExpression) {
  const std::string storedHash(storedHashExpression);
  return "? != '' AND " + storedHash + " = ?";
}

inline std::string boundStoredOrLegacyBmsPathMatchCondition(
    std::string_view storedPathExpression) {
  const std::string storedPath(storedPathExpression);
  return "? != '' AND (" + storedPath + " = ? OR " + storedPath +
         " = '" + std::string(kStoredDocumentsBmsPrefix) + "' || ? OR ? = '" +
         std::string(kStoredDocumentsBmsPrefix) + "' || " + storedPath + ")";
}

inline std::string chartIdentityHashCondition(std::string_view itemAlias,
                                              std::string_view itemColumn,
                                              std::string_view chartAlias,
                                              std::string_view chartColumn) {
  const std::string itemText(itemAlias);
  const std::string itemColumnText(itemColumn);
  const std::string chartText(chartAlias);
  const std::string chartColumnText(chartColumn);
  const std::string itemExpr = itemText + "." + itemColumnText;
  return itemExpr + " != '' AND " + chartText + "." + chartColumnText +
         " = " + itemExpr;
}

inline std::string chartIdentitySha256Condition(std::string_view itemAlias,
                                                std::string_view chartAlias) {
  return chartIdentityHashCondition(itemAlias, "chart_sha256", chartAlias,
                                    "sha256");
}

inline std::string chartIdentityMd5Condition(std::string_view itemAlias,
                                             std::string_view chartAlias) {
  return chartIdentityHashCondition(itemAlias, "chart_md5", chartAlias, "md5");
}

inline std::string chartIdentityPathCondition(std::string_view itemAlias,
                                              std::string_view chartAlias) {
  const std::string itemText(itemAlias);
  const std::string chartText(chartAlias);
  return storedOrLegacyBmsPathMatchCondition(itemText + ".chart_path",
                                             chartText + ".path");
}

inline std::string chartIdentityMatchPredicate(std::string_view itemAlias,
                                               std::string_view chartAlias) {
  return "((" + chartIdentitySha256Condition(itemAlias, chartAlias) +
         ") OR (" + chartIdentityMd5Condition(itemAlias, chartAlias) +
         ") OR (" + chartIdentityPathCondition(itemAlias, chartAlias) + "))";
}

inline std::string chartIdentityPreferenceOrderBy(std::string_view itemAlias,
                                                  std::string_view chartAlias) {
  return "CASE WHEN " + chartIdentitySha256Condition(itemAlias, chartAlias) +
         " THEN 0 WHEN " + chartIdentityMd5Condition(itemAlias, chartAlias) +
         " THEN 1 WHEN " + chartIdentityPathCondition(itemAlias, chartAlias) +
         " THEN 2 ELSE 3 END";
}

inline std::string difficultyShaInstalled(const std::string &entry) {
  return "EXISTS (SELECT 1 FROM chart_meta sha_match WHERE sha_match.sha256 = " +
         entry + ".sha256)";
}

// When both digests are advertised and the SHA is installed, a failed join
// means the supplied pair is inconsistent. Keep the source row for a future
// refresh but don't attach a score, replay or chart index to either digest.
inline std::string difficultyIdentityConflict(const std::string &entry) {
  return "(" + entry + ".sha256 != '' AND " + entry + ".md5 != '' AND " +
         difficultyShaInstalled(entry) + ")";
}

inline std::string difficultyEntryHash(const std::string &entry,
                                       const std::string &column,
                                       const std::string &chart = "cm") {
  return "CASE WHEN " + chart + ".path IS NOT NULL THEN " + chart + "." +
         column + " WHEN " + difficultyIdentityConflict(entry) +
         " THEN '' ELSE " + entry + "." + column + " END";
}

inline std::string matchedChartPathSubquery(
    std::string_view sourceAlias, bool includeTitleTieBreaker = false,
    std::string_view matchAlias = "cm_match") {
  const std::string sourceText(sourceAlias);
  const std::string matchText(matchAlias);
  const std::string sourceSha256 = sourceText + ".sha256";
  const std::string sourceMd5 = sourceText + ".md5";
  std::string query = "(SELECT " + matchText + ".path FROM " +
                      kChartMetaTable + " " + matchText + " WHERE ((" +
                      sourceSha256 + " != '' AND " + matchText +
                      ".sha256 = " + sourceSha256 + " AND (" + sourceMd5 +
                      " = '' OR " + matchText + ".md5 = " + sourceMd5 +
                      ")) OR (" + sourceMd5 +
                      " != '' AND " + matchText + ".md5 = " + sourceMd5 +
                      " AND (" + sourceSha256 + " = '' OR NOT " +
                      difficultyShaInstalled(sourceText) + "))) ORDER BY " +
                      chartSourceOrderBy(matchText);
  if (includeTitleTieBreaker) {
    query += ", " + matchText + ".title COLLATE NOCASE";
  }
  query += " LIMIT 1)";
  return query;
}

inline std::string defaultChartMetaBeforeTargetPredicate(
    std::string_view chartAlias, std::string_view targetAlias) {
  const std::string chartText(chartAlias);
  const std::string targetText(targetAlias);
  const std::string chartTitle = chartText + ".title";
  const std::string targetTitle = targetText + ".target_title";
  return "((" + targetTitle + " IS NOT NULL AND " + chartTitle +
         " IS NULL) OR (" + targetTitle + " IS NOT NULL AND " + chartTitle +
         " IS NOT NULL AND " + chartTitle + " COLLATE NOCASE < " +
         targetTitle + " COLLATE NOCASE) OR ((" + chartTitle +
         " COLLATE NOCASE = " + targetTitle + " COLLATE NOCASE OR (" +
         chartTitle + " IS NULL AND " + targetTitle + " IS NULL)) AND " +
         chartText + ".path < " + targetText + ".target_path))";
}

inline std::string preferredChartPredicate(
    std::string_view alias, std::string_view chartMetaTable = kChartMetaTable) {
  const std::string aliasText(alias);
  const std::string tableText(chartMetaTable);
  const std::string betterPriority = chartSourcePriorityExpr("cm_better");
  const std::string currentPriority = chartSourcePriorityExpr(aliasText);
  const std::string betterArchiveSize =
      chartSourceArchiveSizeExpr("cm_better");
  const std::string currentArchiveSize = chartSourceArchiveSizeExpr(aliasText);

  return "NOT EXISTS (SELECT 1 FROM " + tableText +
         " cm_better WHERE "
         "cm_better.path != " +
         aliasText + ".path AND ((" + aliasText +
         ".sha256 != '' AND cm_better.sha256 = " + aliasText +
         ".sha256) OR (" + aliasText + ".sha256 = '' AND " + aliasText +
         ".md5 != '' AND cm_better.md5 = " + aliasText + ".md5)) AND (" +
         betterPriority + " < " + currentPriority + " OR (" +
         betterPriority + " = " + currentPriority + " AND " +
         betterArchiveSize + " < " + currentArchiveSize + ") OR (" +
         betterPriority + " = " + currentPriority + " AND " +
         betterArchiveSize + " = " + currentArchiveSize +
         " AND cm_better.path < " + aliasText + ".path)))";
}

} // namespace asobmshow::chart_sql
