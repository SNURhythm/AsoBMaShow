// All responses are literal local strings. No platform client or credentials.
#include "ir/IrHttpClient.h"
#include "ir/IrRankingModal.h"
#include "ir/tachi/BokutachiCacheStore.h"
#include "ir/tachi/TachiDriver.h"
#include <filesystem>
#include <iostream>

struct LocalResponses final : ir::IrHttpClient {
  int resolves = 0, pages = 0;
  ir::IrHttpResponse perform(const ir::IrHttpRequest &request,
                             std::stop_token) noexcept override {
    if (request.method == ir::IrHttpMethod::Post) {
      ++resolves;
      return {.statusCode = 200,
              .body = R"({"success":true,"body":{"chart":{"chartID":"demo","game":"bms-7k","data":{"hashSHA256":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","notecount":100}}}})"};
    }
    ++pages;
    return {.statusCode = 200,
            .body = R"({"success":true,"body":{"pbs":[{"game":"bms-7k","chartID":"demo","userID":7,"timeAchieved":1000,"rankingData":{"rank":1,"outOf":1},"scoreData":{"score":150,"lamp":"CLEAR","optional":{}}}],"users":[{"id":7,"username":"local"}]}})"};
  }
};

int main() {
  LocalResponses local;
  auto cache = std::make_shared<ir::tachi::BokutachiCacheStore>();
  std::string diagnostic;
  const auto root = std::filesystem::temp_directory_path() /
      ("ir-ranking-demo-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  if (!std::filesystem::create_directory(root) ||
      !cache->activate(root / "ranking.json", diagnostic)) return 1;
  const ir::IrProviderRuntimeConfig config{.profileId = "local", .serverOrigin = "https://example.invalid"};
  ir::IrChartQuery query{.keyMode = 7, .chartSha256 = std::string(64, 'a'), .totalNotes = 100};
  const ir::tachi::TachiDriver warm(cache), cold;
  for (const auto *driver : {&warm, &warm, &cold}) {
    const auto r = driver->fetchChartRanking(query, config, local, {});
    std::cout << (driver == &warm ? "with-cache" : "without-cache")
              << " notes=" << query.totalNotes << " resolves=" << local.resolves
              << " pages=" << local.pages;
    if (r.ranking) {
      const auto &entry = r.ranking->entries.at(0);
      std::cout << " rate=" << ir::formatIrRankingRate(entry.score, entry.maxScore)
                << " fetched=" << r.ranking->fetchedAtUnixMillis
                << " text=" << ir::formatIrRankingTimestamp(r.ranking->fetchedAtUnixMillis);
    } else {
      std::cout << " rejected=" << r.diagnostic;
    }
    std::cout << "\n";
    query.totalNotes = 200;
  }
  std::filesystem::remove_all(root);
}
