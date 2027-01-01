#include "TachiRankingParser.h"

#include "../../ResultContracts.h"
#include "../IrOutboxModels.h"

#include "TachiFields.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ir::tachi {
namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaximumRankingPageEntries = 100;

std::string malformedDiagnostic(std::string_view message) {
  return sanitizeDiagnostic(message);
}

const Json *successfulBody(const Json &document) {
  if (!document.is_object()) {
    return nullptr;
  }
  const auto success = document.find("success");
  const auto body = document.find("body");
  if (success == document.end() || !success->is_boolean() ||
      !success->get<bool>() || body == document.end() || !body->is_object()) {
    return nullptr;
  }
  return &*body;
}

std::optional<std::string_view> gameFor(const IrChartQuery &query) {
  if (query.keyMode == 7) {
    return "bms-7k";
  }
  if (query.keyMode == 14) {
    return "bms-14k";
  }
  return std::nullopt;
}

bool validUtf8Name(std::string_view value) {
  std::size_t codePoints = 0;
  for (std::size_t offset = 0; offset < value.size();) {
    const auto first = static_cast<unsigned char>(value[offset]);
    std::uint32_t codePoint = 0;
    std::size_t width = 0;
    if (first <= 0x7fU) {
      codePoint = first;
      width = 1;
    } else if (first >= 0xc2U && first <= 0xdfU) {
      codePoint = first & 0x1fU;
      width = 2;
    } else if (first >= 0xe0U && first <= 0xefU) {
      codePoint = first & 0x0fU;
      width = 3;
    } else if (first >= 0xf0U && first <= 0xf4U) {
      codePoint = first & 0x07U;
      width = 4;
    } else {
      return false;
    }
    if (offset + width > value.size()) {
      return false;
    }
    for (std::size_t index = 1; index < width; ++index) {
      const auto continuation =
          static_cast<unsigned char>(value[offset + index]);
      if ((continuation & 0xc0U) != 0x80U) {
        return false;
      }
      codePoint = (codePoint << 6U) | (continuation & 0x3fU);
    }
    if ((width == 3 && codePoint < 0x800U) ||
        (width == 3 && codePoint >= 0xd800U && codePoint <= 0xdfffU) ||
        (width == 4 && codePoint < 0x10000U) || codePoint > 0x10ffffU ||
        codePoint <= 0x1fU || (codePoint >= 0x7fU && codePoint <= 0x9fU)) {
      return false;
    }
    ++codePoints;
    if (codePoints > kMaximumPlayerNameCodePoints) {
      return false;
    }
    offset += width;
  }
  return codePoints > 0;
}

std::optional<std::map<std::int64_t, std::string>>
parseUsers(const Json &users) {
  if (!users.is_array() || users.size() > kMaximumRankingPageEntries) {
    return std::nullopt;
  }
  std::map<std::int64_t, std::string> parsed;
  for (const auto &user : users) {
    if (!user.is_object()) {
      return std::nullopt;
    }
    const auto id = fields::requiredInteger(user, "id");
    const auto username = user.find("username");
    if (!id || *id <= 0 || username == user.end() || !username->is_string()) {
      return std::nullopt;
    }
    const auto &name = username->get_ref<const std::string &>();
    if (!validUtf8Name(name) || !parsed.emplace(*id, name).second) {
      return std::nullopt;
    }
  }
  return parsed;
}

std::optional<IrChartRankingEntry>
parsePb(const Json &pb, const IrChartQuery &query,
        std::string_view expectedChartId,
        std::optional<std::int64_t> authenticatedUserId,
        const std::map<std::int64_t, std::string> &users, int &outOf) {
  if (!pb.is_object()) {
    return std::nullopt;
  }
  const auto expectedGame = gameFor(query);
  const auto game = pb.find("game");
  const auto chartId = pb.find("chartID");
  const auto userId = fields::requiredInteger(pb, "userID");
  const auto rankingData = pb.find("rankingData");
  const auto scoreData = pb.find("scoreData");
  if (!expectedGame || game == pb.end() || !game->is_string() ||
      game->get_ref<const std::string &>() != *expectedGame ||
      chartId == pb.end() || !chartId->is_string() ||
      chartId->get_ref<const std::string &>() != expectedChartId || !userId ||
      *userId <= 0 || rankingData == pb.end() || !rankingData->is_object() ||
      scoreData == pb.end() || !scoreData->is_object()) {
    return std::nullopt;
  }
  const auto user = users.find(*userId);
  if (user == users.end()) {
    return std::nullopt;
  }

  const auto rank = fields::requiredInteger(*rankingData, "rank");
  const auto rowOutOf = fields::requiredInteger(*rankingData, "outOf");
  if (!rank || !rowOutOf || *rank <= 0 || *rowOutOf <= 0 || *rank > *rowOutOf ||
      *rank > std::numeric_limits<int>::max() ||
      *rowOutOf > static_cast<std::int64_t>(kMaximumRankingEntries)) {
    return std::nullopt;
  }
  if (outOf == 0) {
    outOf = static_cast<int>(*rowOutOf);
  } else if (outOf != *rowOutOf) {
    return std::nullopt;
  }

  const auto score = fields::requiredInteger(*scoreData, "score");
  const auto lamp = scoreData->find("lamp");
  const auto maximumScore =
      result_contract::maximumScoreForNotes(query.totalNotes);
  if (!maximumScore || !score || *score < 0 || *score > *maximumScore ||
      *score > std::numeric_limits<int>::max() || lamp == scoreData->end() ||
      !lamp->is_string()) {
    return std::nullopt;
  }
  const auto clearType = fields::mapBmsLamp(lamp->get_ref<const std::string &>());
  if (!clearType) {
    return std::nullopt;
  }

  const auto optional = scoreData->find("optional");
  if (optional == scoreData->end() || !optional->is_object()) {
    return std::nullopt;
  }
  IrChartRankingEntry entry;
  const auto judgements = scoreData->find("judgements");
  if (judgements != scoreData->end() && !judgements->is_null() &&
      !fields::parseJudgements(*judgements, entry)) {
    return std::nullopt;
  }
  if (!fields::parseTiming(*optional, entry) ||
      !fields::readOptionalNonnegativeInt(*optional, "bp", entry.badPoints) ||
      !fields::readOptionalNonnegativeInt(*optional, "maxCombo", entry.maxCombo)) {
    return std::nullopt;
  }

  const auto validatePair =
      [totalNotes = query.totalNotes](std::optional<int> &early,
                                     std::optional<int> &late,
                                     const std::optional<int> &total) {
        if (early.has_value() != late.has_value()) {
          early.reset();
          late.reset();
          return;
        }
        if (!early) {
          return;
        }
        const std::int64_t sum = static_cast<std::int64_t>(*early) + *late;
        if (sum > totalNotes || (total && sum != *total)) {
          early.reset();
          late.reset();
        }
      };
  validatePair(entry.earlyPGreat, entry.latePGreat, entry.pGreat);
  validatePair(entry.earlyGreat, entry.lateGreat, entry.great);
  validatePair(entry.earlyGood, entry.lateGood, entry.good);
  validatePair(entry.earlyBad, entry.lateBad, entry.bad);
  validatePair(entry.earlyPoor, entry.latePoor, entry.poor);

  if (!entry.pGreat && !entry.great) {
    // Each timing pair is now either complete or empty. Without totals we
    // can retain the two scoring pairs only if they reproduce the EX score.
    bool consistent = false;
    if (entry.earlyPGreat && entry.earlyGreat) {
      const std::int64_t timingPGreat =
          static_cast<std::int64_t>(*entry.earlyPGreat) + *entry.latePGreat;
      const std::int64_t timingGreat =
          static_cast<std::int64_t>(*entry.earlyGreat) + *entry.lateGreat;
      consistent = timingPGreat + timingGreat <= query.totalNotes &&
                   timingPGreat * 2 + timingGreat == *score;
    }
    if (!consistent) {
      entry.earlyPGreat.reset();
      entry.latePGreat.reset();
      entry.earlyGreat.reset();
      entry.lateGreat.reset();
    }
  }

  std::optional<std::int64_t> achievedAt;
  const auto time = pb.find("timeAchieved");
  if (time == pb.end()) {
    return std::nullopt;
  }
  if (!time->is_null()) {
    const auto parsed = fields::jsonInteger(*time);
    if (!parsed || *parsed < 0) {
      return std::nullopt;
    }
    if (*parsed > 0) {
      achievedAt = *parsed;
    }
  }

  entry.rank = static_cast<int>(*rank);
  entry.providerEntryId = std::to_string(*userId);
  entry.playerName = user->second;
  entry.score = static_cast<int>(*score);
  entry.maxScore = *maximumScore;
  entry.clearType = *clearType;
  entry.achievedAtUnixMillis = achievedAt;
  entry.currentUser = authenticatedUserId && *userId == *authenticatedUserId;
  return entry;
}

} // namespace

TachiRankingIdentityOutcome
parseRankingIdentityResponse(std::string_view body) noexcept {
  try {
    if (body.size() > kMaximumRankingResponseBytes) {
      return {.status = ChartRankingStatus::OversizedResponse,
              .diagnostic = malformedDiagnostic(
                  "Tachi identity response exceeded the size limit")};
    }
    const Json document = Json::parse(body);
    const Json *responseBody = successfulBody(document);
    if (!responseBody) {
      return {.diagnostic = malformedDiagnostic(
                  "Tachi identity response envelope is invalid")};
    }
    const auto userId = fields::requiredInteger(*responseBody, "whoami");
    if (!userId || *userId <= 0) {
      return {.diagnostic = malformedDiagnostic(
                  "Tachi identity response has no authenticated user")};
    }
    return {.status = ChartRankingStatus::Succeeded, .userId = *userId};
  } catch (...) {
    return {.diagnostic =
                malformedDiagnostic("Tachi identity response parsing failed")};
  }
}

TachiChartResolveOutcome
parseChartResolveResponse(std::string_view body,
                          const IrChartQuery &query) noexcept {
  try {
    if (body.size() > kMaximumRankingResponseBytes) {
      return {.status = ChartRankingStatus::OversizedResponse,
              .diagnostic = malformedDiagnostic(
                  "Tachi chart response exceeded the size limit")};
    }
    const Json document = Json::parse(body);
    const Json *responseBody = successfulBody(document);
    const auto expectedGame = gameFor(query);
    if (!responseBody || !expectedGame) {
      return {.diagnostic = malformedDiagnostic(
                  "Tachi chart response envelope is invalid")};
    }
    const auto chart = responseBody->find("chart");
    if (chart == responseBody->end() || !chart->is_object()) {
      return {.diagnostic =
                  malformedDiagnostic("Tachi chart response is invalid")};
    }
    const auto chartId = chart->find("chartID");
    const auto game = chart->find("game");
    const auto data = chart->find("data");
    if (chartId == chart->end() || !chartId->is_string() ||
        !fields::validChartId(chartId->get_ref<const std::string &>()) ||
        game == chart->end() || !game->is_string() ||
        game->get_ref<const std::string &>() != *expectedGame ||
        data == chart->end() || !data->is_object()) {
      return {.diagnostic =
                  malformedDiagnostic("Tachi resolved chart is invalid")};
    }
    const auto hash = data->find("hashSHA256");
    const auto noteCount = fields::requiredInteger(*data, "notecount");
    if (hash == data->end() || !hash->is_string() ||
        hash->get_ref<const std::string &>() != query.chartSha256 ||
        !noteCount || *noteCount != query.totalNotes) {
      return {.diagnostic = malformedDiagnostic(
                  "Tachi resolved chart does not match the request")};
    }
    return {.status = ChartRankingStatus::Succeeded,
            .chartId = chartId->get<std::string>(),
            .noteCount = static_cast<int>(*noteCount)};
  } catch (...) {
    return {.diagnostic =
                malformedDiagnostic("Tachi chart response parsing failed")};
  }
}

TachiRankingPageOutcome
parseRankingPageResponse(std::string_view body, const IrChartQuery &query,
                         std::string_view expectedChartId,
                         std::optional<std::int64_t>
                             authenticatedUserId) noexcept {
  try {
    if (body.size() > kMaximumRankingResponseBytes) {
      return {.status = ChartRankingStatus::OversizedResponse,
              .diagnostic = malformedDiagnostic(
                  "Tachi ranking response exceeded the size limit")};
    }
    if (query.totalNotes <= 0 ||
        !result_contract::maximumScoreForNotes(query.totalNotes) ||
        !gameFor(query) || !fields::validChartId(expectedChartId) ||
        (authenticatedUserId && *authenticatedUserId <= 0)) {
      return {.diagnostic =
                  malformedDiagnostic("Tachi ranking request is invalid")};
    }
    const Json document = Json::parse(body);
    const Json *responseBody = successfulBody(document);
    if (!responseBody) {
      return {.diagnostic = malformedDiagnostic(
                  "Tachi ranking response envelope is invalid")};
    }
    const auto pbs = responseBody->find("pbs");
    const auto usersJson = responseBody->find("users");
    if (pbs == responseBody->end() || !pbs->is_array() ||
        usersJson == responseBody->end() ||
        pbs->size() > kMaximumRankingPageEntries) {
      return {.diagnostic =
                  malformedDiagnostic("Tachi ranking page is invalid")};
    }
    const auto users = parseUsers(*usersJson);
    if (!users) {
      return {.diagnostic =
                  malformedDiagnostic("Tachi ranking user data is invalid")};
    }

    TachiRankingPage page;
    page.entries.reserve(pbs->size());
    page.userIds.reserve(pbs->size());
    std::set<std::int64_t> seenUsers;
    int previousRank = 0;
    for (const auto &pb : *pbs) {
      const auto userId = fields::requiredInteger(pb, "userID");
      if (!userId || !seenUsers.insert(*userId).second) {
        return {.diagnostic = malformedDiagnostic(
                    "Tachi ranking page has duplicate users")};
      }
      const auto rankingData = pb.find("rankingData");
      if (rankingData != pb.end() && rankingData->is_object()) {
        const auto outOf = fields::requiredInteger(*rankingData, "outOf");
        if (outOf &&
            *outOf > static_cast<std::int64_t>(kMaximumRankingEntries)) {
          return {.status = ChartRankingStatus::OversizedResponse,
                  .diagnostic = malformedDiagnostic(
                      "Tachi ranking has too many entries")};
        }
      }
      auto entry = parsePb(pb, query, expectedChartId, authenticatedUserId,
                           *users, page.outOf);
      if (!entry || entry->rank < previousRank) {
        return {.diagnostic =
                    malformedDiagnostic("Tachi ranking row is invalid")};
      }
      previousRank = entry->rank;
      page.userIds.push_back(*userId);
      page.entries.push_back(std::move(*entry));
    }
    return {.status = ChartRankingStatus::Succeeded, .page = std::move(page)};
  } catch (...) {
    return {.diagnostic =
                malformedDiagnostic("Tachi ranking response parsing failed")};
  }
}

TachiRankingPageOutcome
parseNearbyRankingResponse(std::string_view body, const IrChartQuery &query,
                           std::string_view expectedChartId,
                           std::int64_t authenticatedUserId) noexcept {
  try {
    const auto chart = parseChartResolveResponse(body, query);
    if (chart.status != ChartRankingStatus::Succeeded ||
        chart.chartId != expectedChartId || authenticatedUserId <= 0) {
      return {.status = chart.status == ChartRankingStatus::OversizedResponse
                            ? chart.status : ChartRankingStatus::MalformedResponse,
              .diagnostic = "Tachi nearby ranking chart is invalid"};
    }
    const Json document = Json::parse(body);
    const auto &response = document.at("body");
    const auto &own = response.at("pb");
    const auto &above = response.at("adjacentAbove");
    const auto &below = response.at("adjacentBelow");
    auto users = parseUsers(response.at("users"));
    if (!users || fields::requiredInteger(own, "userID") != authenticatedUserId ||
        !above.is_array() || !below.is_array() ||
        above.size() > 5 || below.size() > 5) {
      return {.diagnostic = "Tachi nearby ranking data is invalid"};
    }
    // This endpoint includes profiles for neighbors only. Identity comes
    // from /status; an absent display name must not suppress the player's PB.
    users->try_emplace(authenticatedUserId, "");
    TachiRankingPage page;
    auto ownEntry = parsePb(own, query, expectedChartId, authenticatedUserId,
                            *users, page.outOf);
    if (!ownEntry) return {.diagnostic = "Tachi nearby player is invalid"};
    const int ownRank = ownEntry->rank;
    std::set<std::string> identities{std::to_string(authenticatedUserId)};
    const auto append = [&](const Json &rows, bool preceding) {
      for (const auto &pb : rows) {
        auto entry = parsePb(pb, query, expectedChartId, authenticatedUserId,
                             *users, page.outOf);
        if (!entry || !identities.insert(entry->providerEntryId).second ||
            (preceding ? entry->rank > ownRank : entry->rank < ownRank)) {
          return false;
        }
        page.entries.push_back(std::move(*entry));
      }
      return true;
    };
    const bool validAbove = append(above, true);
    page.entries.push_back(std::move(*ownEntry));
    if (!validAbove || !append(below, false)) {
      return {.diagnostic = "Tachi nearby ranking row is invalid"};
    }
    std::stable_sort(page.entries.begin(), page.entries.end(),
                     [](const auto &a, const auto &b) { return a.rank < b.rank; });
    for (const auto &entry : page.entries) {
      page.userIds.push_back(std::stoll(entry.providerEntryId));
    }
    return {.status = ChartRankingStatus::Succeeded, .page = std::move(page)};
  } catch (...) {
    return {.diagnostic = "Tachi nearby ranking response parsing failed"};
  }
}

} // namespace ir::tachi
