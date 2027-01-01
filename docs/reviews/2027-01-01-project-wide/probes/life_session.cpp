#include "repositories/ChartRepository.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sqlite3.h>

int main() {
  namespace fs = std::filesystem;
  auto home = fs::current_path();
  if (setenv("HOME", home.c_str(), 1)) return 1;
  const auto path = home / "life_session.db";
  if (fs::exists(path)) return 2;
  ChartRepository charts(path);
  const bool ready = charts.EnsureReady();
  if (!ready || !charts.OpenSession()) return 3;
  sqlite3 *other = nullptr;
  if (sqlite3_open_v2(path.c_str(), &other, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK)
    return 4;
  if (sqlite3_exec(other, "PRAGMA locking_mode=EXCLUSIVE; BEGIN EXCLUSIVE;", nullptr,
                   nullptr, nullptr) != SQLITE_OK) {
    sqlite3_close(other);
    return 5;
  }
  auto once = charts.OpenSession();
  sqlite3_exec(other, "ROLLBACK", nullptr, nullptr, nullptr);
  sqlite3_close(other);
  auto retry = charts.OpenSession();
  std::printf("ready=%d openedDuringLock=%d openedAfterUnlock=%d\n",
              ready, once.has_value(), retry.has_value());
}
