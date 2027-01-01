#include "skin/beatoraja/LuaSkinFileIo.h"
#include "skin/beatoraja/GameplaySkinBuiltinCatalog.h"
#include "skin/beatoraja/LuaSkinAudioHost.h"
#include "skin/beatoraja/LuaSkinHostModules.h"
#include "gameplay_skin_ledger_evidence.h"
#include "skin/beatoraja/LuaSkinHttpClient.h"
#include "skin/beatoraja/LuaSkinLegacyInputHost.h"
#include "skin/beatoraja/LuaSkinRuntime.h"
#include "skin/beatoraja/Skin2DRenderer.h"

#include "skin/SkinStoragePaths.h"
#include "skin/beatoraja/LuaSkinFileSystem.h"
#include "skin/package/SkinPathPolicy.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include "skin/package/SkinTreeSnapshotter.h"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <atomic>
#include <algorithm>
#include <cstdint>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace skin;

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

void writeText(const fs::path &path, std::string_view value) {
  fs::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(value.data(), static_cast<std::streamsize>(value.size()));
}

class TempDirectory {
public:
  TempDirectory() {
    static std::atomic_uint64_t serial{0};
    do {
      root_ = fs::temp_directory_path() /
              ("asobmashow-lua-host-contract-" +
               std::to_string(++serial));
    } while (!fs::create_directory(root_));
  }

  ~TempDirectory() {
    std::error_code ignored;
    fs::remove_all(root_, ignored);
  }

  const fs::path &root() const noexcept { return root_; }

private:
  fs::path root_;
};

class AcceptFiles final : public SkinAliasDetector {
public:
  SkinRejectedLinkKind inspectNoFollow(const fs::path &) const override {
    return SkinRejectedLinkKind::None;
  }
};

struct FakeHttpCall {
  std::string url;
  int timeoutMilliseconds = 0;
  LuaSkinHttpLimits limits;
  int connects = 0;
  int responses = 0;
  int reads = 0;
  int disconnects = 0;
};

struct FakeHttpState {
  std::function<void()> onRead;
  std::vector<FakeHttpCall> calls;
  int connects = 0;
  int responses = 0;
  int reads = 0;
  int disconnects = 0;
  bool destroyed = false;
};

class FakeHttpConnection final : public LuaSkinHttpConnection {
public:
  FakeHttpConnection(std::shared_ptr<FakeHttpState> state, std::size_t call)
      : state_(std::move(state)), call_(call), url_(state_->calls[call].url) {}

  void setResponseLimitBytes(std::size_t maximumBytes) noexcept override {
    state_->calls[call_].limits.maximumBytes = maximumBytes;
  }

  std::optional<std::string> connect() noexcept override {
    ++state_->connects;
    ++state_->calls[call_].connects;
    if (url_.ends_with("/transport-error")) {
      return "fixture transport failure";
    }
    connected_ = true;
    return std::nullopt;
  }

  LuaSkinHttpCodeResult responseCode() noexcept override {
    ++state_->responses;
    ++state_->calls[call_].responses;
    if (url_.ends_with("/response-error")) {
      return {.failure = "fixture response failure"};
    }
    return {.code = url_.ends_with("/legacy") ? 206 : 204};
  }

  LuaSkinHttpBodyResult readBody() noexcept override {
    if (state_->onRead) state_->onRead();
    ++state_->reads;
    ++state_->calls[call_].reads;
    if (url_.ends_with("/read-error")) {
      return {.failure = "fixture read failure"};
    }
    const std::string_view url = url_;
    if (url.ends_with("/utf8")) {
      return {.body = "alpha\r\n\xED\x95\x9C\xEA\xB8\x80\nomega"};
    }
    if (url.ends_with("/malformed")) {
      return {.body = std::string("\xFF\n", 2)};
    }
    if (url.ends_with("/truncated-utf8")) {
      return {.body = std::string("\xE2\x82\n", 3)};
    }
    if (url.ends_with("/line-limit")) {
      std::string body;
      body.reserve(2 * 1025);
      for (int index = 0; index < 1025; ++index) {
        body += "x\n";
      }
      return {.body = std::move(body)};
    }
    if (url.ends_with("/char-limit")) {
      return {.body = std::string(65536, 'a')};
    }
    if (url.ends_with("/char-limit-with-newline")) {
      return {.body = std::string(32768, 'a') + "\n" +
                      std::string(32768, 'b')};
    }
    if (url.ends_with("/utf16-limit")) {
      std::string body;
      body.reserve(32768 * 4);
      for (int index = 0; index < 32768; ++index) {
        body.append("\xF0\x9F\x98\x80", 4);
      }
      return {.body = std::move(body)};
    }
    if (url.ends_with("/utf16-overflow")) {
      std::string body;
      body.reserve(32768 * 4 + 1);
      for (int index = 0; index < 32768; ++index) {
        body.append("\xF0\x9F\x98\x80", 4);
      }
      body.push_back('x');
      return {.body = std::move(body)};
    }
    if (url.ends_with("/char-overflow")) {
      return {.body = std::string(65537, 'a')};
    }
    if (url.ends_with("/legacy")) {
      return {.body = "first\r\n\xED\x95\x9C\xEA\xB8\x80\nlast"};
    }
    return {.body = "ok"};
  }

  void disconnect() noexcept override {
    if (!disconnected_) {
      disconnected_ = true;
      ++state_->disconnects;
      ++state_->calls[call_].disconnects;
    }
  }

private:
  std::shared_ptr<FakeHttpState> state_;
  std::size_t call_ = 0;
  std::string url_;
  bool connected_ = false;
  bool disconnected_ = false;
};

class FakeHttpTransport final : public LuaSkinHttpTransport {
public:
  explicit FakeHttpTransport(std::shared_ptr<FakeHttpState> state)
      : state_(std::move(state)) {}

  ~FakeHttpTransport() override { state_->destroyed = true; }

  LuaSkinHttpOpenResult open(std::string_view url, int timeoutMilliseconds,
                             LuaSkinHttpLimits limits) override {
    state_->calls.push_back({.url = std::string(url),
                             .timeoutMilliseconds = timeoutMilliseconds,
                             .limits = limits});
    return {.connection = std::make_unique<FakeHttpConnection>(
                state_, state_->calls.size() - 1)};
  }

private:
  std::shared_ptr<FakeHttpState> state_;
};

struct FakeAudioPlayCall {
  LuaSkinAudioIdentity identity;
  float volume = 0.0F;
  bool loop = false;
  bool operator==(const FakeAudioPlayCall &) const = default;
};

struct FakeAudioState {
  std::vector<std::string> loads;
  std::vector<FakeAudioPlayCall> plays;
  std::vector<LuaSkinAudioIdentity> stops;
  std::vector<LuaSkinAudioIdentity> disposals;
  bool destroyed = false;
};

class FakeAudioBackend final : public LuaSkinAudioBackend {
public:
  explicit FakeAudioBackend(std::shared_ptr<FakeAudioState> state)
      : state_(std::move(state)) {}

  ~FakeAudioBackend() override { state_->destroyed = true; }

  float systemVolume() const noexcept override { return 0.25F; }

  std::optional<LuaSkinAudioIdentity>
  load(const fs::path &path, std::stop_token) noexcept override {
    const std::string value = path.generic_string();
    state_->loads.push_back(value);
    if (value.ends_with("/missing.ogg")) {
      return std::nullopt;
    }
    return LuaSkinAudioIdentity{.value = ++nextIdentity_};
  }

  void play(LuaSkinAudioIdentity identity, float volume,
            bool loop) noexcept override {
    state_->plays.push_back(
        {.identity = identity, .volume = volume, .loop = loop});
  }

  void stop(LuaSkinAudioIdentity identity) noexcept override {
    state_->stops.push_back(identity);
  }

  void dispose(LuaSkinAudioIdentity identity) noexcept override {
    state_->disposals.push_back(identity);
  }

private:
  std::shared_ptr<FakeAudioState> state_;
  std::uint64_t nextIdentity_ = 0;
};

struct RuntimeHarness {
  std::unique_ptr<LuaSkinRuntime> runtime;
  LuaSkinFileSystem *fileSystem = nullptr;
};

class HostContractFixture {
public:
  HostContractFixture()
      : roots{.visiblePackages = temp.root() / "visible",
              .privateRevisions =
                  temp.root() / "HOST_ROOT_MUST_NOT_LEAK" / "revisions",
              .privateCatalog = temp.root() / "catalog",
              .profileOverlays = temp.root() / "overlays"},
        package(*normalizePackageId("HostContract").package) {
    const fs::path source = temp.root() / "source";
    writeText(source / "skin/shape.luaskin", R"lua(
if not skin_config then return {type = 0} end

local expected = {
  enabled_options = true,
  file_path = true,
  get_path = true,
  offset = true,
  option = true,
}
local count = 0
for key, _ in pairs(skin_config) do
  assert(expected[key], "unexpected skin_config key: " .. tostring(key))
  count = count + 1
end
assert(count == 5, "skin_config must contain exactly five keys")
for key, _ in pairs(expected) do
  assert(skin_config[key] ~= nil, "missing skin_config key: " .. key)
end

assert(skin_config.option.First == 7)
assert(skin_config.option.Second == 11)
assert(skin_config.option.Third == 7)
assert(#skin_config.enabled_options == 3)
assert(skin_config.enabled_options[1] == 7)
assert(skin_config.enabled_options[2] == 11)
assert(skin_config.enabled_options[3] == 7)
assert(skin_config.file_path.Frame == "red")
assert(skin_config.offset.Authored.x == 1)
assert(skin_config.offset.Authored.y == 2)
assert(skin_config.offset.Authored.w == 3)
assert(skin_config.offset.Authored.h == 4)
assert(skin_config.offset.Authored.r == 5)
assert(skin_config.offset.Authored.a == 6)
return {}
)lua");
    writeText(source / "skin/get_path.luaskin", R"lua(
if not skin_config then return {type = 0} end
local path = skin_config.get_path("parts/frame/*/panel.png")
assert(path == "skin/HostContract/skin/parts/frame/red/panel.png")
assert(not path:find("HOST_ROOT_MUST_NOT_LEAK", 1, true))
local full_filename = skin_config.get_path("parts/background/*.png")
assert(full_filename == "skin/HostContract/skin/parts/background/bg.png")
assert(skin_config.get_path("parts/theme/bg-*.png") ==
       "skin/HostContract/skin/parts/theme/bg-red.png")
assert(skin_config.get_path("parts/legacy/bg-*.png") ==
       "skin/HostContract/skin/parts/legacy/bg-bg-red.png")
local ordinary = skin_config.get_path("parts/static/logo.png")
assert(ordinary == "skin/HostContract/skin/parts/static/logo.png")
return {}
)lua");
    writeText(source / "skin/get_path_source_semantics.luaskin", R"lua(
if not skin_config then return {type = 0} end
local requests = {
  "parts/random/*.png",
  "parts/frame/*/panel.png",
  "parts/frame/*/variant-*.png",
  "/etc/*",
  "../../outside/*",
  "parts/frame/*/panel.png",
  "parts/frame/*",
}
local path = skin_config.get_path(requests[skin_config.option.Case])
assert(type(path) == "string")
assert(path:find("skin/HostContract/skin/", 1, true) == 1,
       "get_path must retain Beatoraja's entry-parent path")
if skin_config.option.Case == 3 then
  assert(path == "skin/HostContract/skin/parts/frame/*/variant-red/variant-*.png",
         "get_path must substitute at the complete request's last wildcard")
end
if skin_config.option.Case == 1 then
  assert(path == "skin/HostContract/skin/parts/random/fallback.png",
         "unconfigured wildcards use the ordinary source directory scan")
end
assert(not path:find("HOST_ROOT_MUST_NOT_LEAK", 1, true),
       "get_path must not leak the host revision root")
return {}
)lua");
    writeText(source / "skin/captured_get_path.luaskin", R"lua(
if not skin_config then return {type = 0} end
local captured_get_path = skin_config.get_path
return {
  after_render = function()
    return captured_get_path("parts/frame/*/panel.png")
  end,
}
)lua");
    writeText(source / "skin/system/get_path_parent_dofile.luaskin", R"lua(
if not skin_config then return {type = 0} end
local path = skin_config.get_path("../customize/settings/7keys/default.lua")
assert(path == "skin/HostContract/skin/system/../customize/settings/7keys/default.lua")
local settings = dofile(path)
assert(settings.marker == "parent-selected")
return {}
)lua");
    writeText(source / "skin/main_state_lookup_defaults.luaskin", R"lua(
if not skin_config then return {type = 0} end
assert(main_state.option(2147483647) == false)
assert(main_state.number(2147483647) == 0)
assert(main_state.float_number(2147483647) == 0)
assert(main_state.text(2147483647) == '')
return {}
)lua");
    writeText(source / "skin/main_state_selected_surface.luaskin", R"lua(
local state = require("main_state")
if not skin_config then
  assert(next(state) == nil)
  return {type = 0}
end
for _, name in ipairs({
  "event_index", "exscore", "float_number", "gauge", "gauge_type",
  "judge", "key_pressed", "number", "option", "rate", "set_timer",
  "set_volume_bg", "set_volume_key", "set_volume_sys", "text", "time",
  "timer", "volume_bg", "volume_key", "volume_sys"
}) do
  assert(type(state[name]) == "function", "missing main_state." .. name)
end
assert(state.timer_off_value == -9223372036854775808)
assert(state.option(170) == true)
assert(state.event_index(12) == 9)
assert(state.number(90) == 900)
assert(state.event_index(90) == 90)
assert(state.exscore() == 456)
assert(state.gauge() == 62.5)
assert(state.gauge_type() == 3)
assert(state.judge(2) == 7)
assert(state.rate() == 91.25)
assert(state.time() == 123456)
assert(state.volume_bg() == 0.3)
assert(state.volume_key() == 0.4)
assert(state.volume_sys() == 0.5)
assert(state.key_pressed(29))
assert(state.key_pressed("A"))
assert(not state.key_pressed("No Such Key"))
assert(state.set_volume_bg(0.25) == true)
assert(state.set_volume_key(0.35) == true)
assert(state.set_volume_sys(0.45) == true)
assert(math.abs(state.volume_bg() - 0.25) < 0.000001)
assert(math.abs(state.volume_key() - 0.35) < 0.000001)
assert(math.abs(state.volume_sys() - 0.45) < 0.000001)
assert(state.set_timer(10000, 789) == true)
assert(state.timer(10000) == 789)
assert(not pcall(function() state.set_timer(9999, 1) end))
return {}
)lua");
    writeText(source / "skin/io_lines.luaskin", R"lua(
if not skin_config then return {type = 0} end

local lines = {}
for line in io.lines("io_lines.txt") do
  lines[#lines + 1] = line
end
assert(#lines == 3)
assert(lines[1] == "one")
assert(lines[2] == "two")
assert(lines[3] == "three")
assert(io.lines()() == nil)
assert(io.lines(nil)() == nil)
return {}
)lua");
    writeText(source / "skin/io_large_read.luaskin", R"lua(
if not skin_config then return {type = 0} end

local file = assert(io.open("io_large_read.txt", "rb"))
assert(file:read(2147483647) == "abc")
assert(file:seek("set", 0) == 0)
assert(file:read("*a") == "abc")
assert(file:close())
return {}
)lua");
    writeText(source / "skin/io_utf8_path.luaskin", R"lua(
if not skin_config then return {type = 0} end

local file = assert(io.open("\230\151\165\230\156\172\232\170\158/\232\170\173\227\129\191\232\190\188\227\129\191.txt", "rb"))
assert(file:read("*a") == "utf8-host-path")
assert(file:close())
return {}
)lua");
    writeText(source / "skin/http_surface.luaskin", R"lua(
if not skin_config then
  assert(next(main_state) == nil)
  return {type = 0}
end

local http_names = {http_get = true, http_get_lines = true, http_get_async = true, http_poll = true, http_cancel = true}
local http_count = 0
for name, value in pairs(main_state) do
  if name:sub(1, 5) == "http_" then
    assert(http_names[name] and type(value) == "function",
           "unexpected main_state HTTP member: " .. tostring(name))
    http_count = http_count + 1
  end
end
assert(http_count == 5)

local lines, lines_ok = main_state.http_get_lines("https://fixture/utf8")
assert(lines_ok == true and #lines == 3)
assert(lines[1] == "alpha" and lines[2] == "\237\149\156\234\184\128" and lines[3] == "omega")
local text, text_ok = main_state.http_get("http://fixture/utf8")
assert(text_ok == true and text == "alpha\n\237\149\156\234\184\128\nomega")

local bounded, bounded_ok = main_state.http_get_lines("https://fixture/line-limit")
assert(bounded_ok == true and #bounded == 1025 and bounded[1025] == "x")
local exact, exact_ok = main_state.http_get("https://fixture/char-limit")
assert(exact_ok == true and #exact == 65536)
local exact_with_newline, newline_ok = main_state.http_get("https://fixture/char-limit-with-newline")
assert(newline_ok == true and #exact_with_newline == 65537)
local utf16_exact, utf16_exact_ok = main_state.http_get("https://fixture/utf16-limit")
assert(utf16_exact_ok == true and #utf16_exact == 131072)
local overflow, overflow_error = main_state.http_get_lines("https://fixture/char-overflow", nil, 65536)
assert(overflow == nil and overflow_error == "response is too large")
local utf16_overflow, utf16_overflow_error = main_state.http_get_lines("https://fixture/utf16-overflow", nil, 131072)
assert(utf16_overflow == nil and utf16_overflow_error == "response is too large")

local malformed, malformed_ok = main_state.http_get_lines("https://fixture/malformed")
assert(malformed_ok == true and #malformed == 1 and malformed[1] == "\239\191\189")
local truncated, truncated_ok = main_state.http_get_lines("https://fixture/truncated-utf8")
assert(truncated_ok == true and #truncated == 1 and truncated[1] == "\239\191\189")
assert(select(2, main_state.http_get("https://fixture/timeout-low", 0)) == true)
assert(select(2, main_state.http_get("https://fixture/timeout-high", 999999)) == true)
local failed, failure = main_state.http_get("https://fixture/transport-error")
assert(failed == nil and failure == "fixture transport failure")
local response_failed, response_failure = main_state.http_get("https://fixture/response-error")
assert(response_failed == nil and response_failure == "fixture response failure")
local read_failed, read_failure = main_state.http_get("https://fixture/read-error")
assert(read_failed == nil and read_failure == "fixture read failure")
local denied, denial = main_state.http_get("file:///tmp/denied")
assert(denied == nil and denial == "unsupported scheme: file")
local missing_scheme, missing_scheme_error = main_state.http_get("fixture/missing-scheme")
assert(missing_scheme == nil and missing_scheme_error == "URI is not absolute")
local malformed_uri, malformed_uri_error = main_state.http_get("http://bad host/x")
assert(malformed_uri == nil and malformed_uri_error == "Illegal character in URI")
assert(not pcall(function() main_state.http_get() end))

local url = luajava.newInstance("java.net.URL", "https://fixture/legacy")
local url_members = 0
for name in pairs(url) do assert(name == "openConnection"); url_members = url_members + 1 end
assert(url_members == 1)
local connection = url:openConnection()
local connection_members = {
  setRequestMethod = true, setConnectTimeout = true, connect = true,
  getResponseCode = true, getInputStream = true, setResponseLimitBytes = true,
}
local connection_count = 0
for name in pairs(connection) do
  assert(connection_members[name]); connection_count = connection_count + 1
end
assert(connection_count == 6)
assert(connection:setResponseLimitBytes(1048576) == nil)
assert(connection:setRequestMethod("GET") == nil)
assert(select('#', connection:setRequestMethod("GET")) == 1)
assert(connection:setConnectTimeout(-7) == nil)
assert(select('#', connection:setConnectTimeout(-7)) == 1)
assert(connection:connect() == nil and connection:connect() == nil)
assert(select('#', connection:connect()) == 1)
assert(connection:getResponseCode() == 206)
connection:setResponseLimitBytes(2 * 1048576)
local input = connection:getInputStream()
assert(luajava.newInstance("java.io.InputStreamReader", input) == input)
local reader = luajava.newInstance("java.io.BufferedReader", input)
assert(reader == input)
local reader_members = 0
for name in pairs(reader) do assert(name == "readLine" or name == "close"); reader_members = reader_members + 1 end
assert(reader_members == 2)
assert(reader:readLine() == "first")
assert(reader:readLine() == "\237\149\156\234\184\128")
assert(reader:readLine() == "last")
assert(reader:readLine() == nil and reader:readLine() == nil)
assert(select('#', reader:readLine()) == 1)
assert(reader:close() == nil)
assert(not pcall(function() reader:readLine() end))

local default_connection = luajava.newInstance("java.net.URL", "https://fixture/default"):openConnection()
assert(default_connection:getResponseCode() == 204)
local maximum_connection = luajava.newInstance("java.net.URL", "https://fixture/maximum"):openConnection()
maximum_connection:setConnectTimeout(999999)
assert(maximum_connection:getResponseCode() == 204)

local bad_method = luajava.newInstance("java.net.URL", "https://fixture/bad-method"):openConnection()
local bad_method_ok, bad_method_error = pcall(function() bad_method:setRequestMethod("POST") end)
assert(not bad_method_ok and tostring(bad_method_error):find("Legacy Lua skin HTTP method denied: POST", 1, true))
local bad_scheme = luajava.newInstance("java.net.URL", "file:///tmp/denied"):openConnection()
local bad_scheme_ok, bad_scheme_error = pcall(function() bad_scheme:connect() end)
assert(not bad_scheme_ok and tostring(bad_scheme_error):find("Legacy Lua skin HTTP connection failed: unsupported scheme: file", 1, true))
local bad_transport = luajava.newInstance("java.net.URL", "https://fixture/transport-error"):openConnection()
local bad_transport_ok, bad_transport_error = pcall(function() bad_transport:getResponseCode() end)
assert(not bad_transport_ok and tostring(bad_transport_error):find("Legacy Lua skin HTTP connection failed: fixture transport failure", 1, true))
local bad_response = luajava.newInstance("java.net.URL", "https://fixture/response-error"):openConnection()
local bad_response_ok, bad_response_error = pcall(function() bad_response:getResponseCode() end)
assert(not bad_response_ok and tostring(bad_response_error):find("Legacy Lua skin HTTP response failed: fixture response failure", 1, true))
local bad_read = luajava.newInstance("java.net.URL", "https://fixture/read-error"):openConnection()
local bad_read_ok, bad_read_error = pcall(function() bad_read:getInputStream() end)
assert(not bad_read_ok and tostring(bad_read_error):find("Legacy Lua skin HTTP read failed: fixture read failure", 1, true))
local malformed_uri = luajava.newInstance("java.net.URL", "http://bad host/x"):openConnection()
local malformed_uri_ok, malformed_uri_error = pcall(function() malformed_uri:connect() end)
assert(not malformed_uri_ok and tostring(malformed_uri_error):find("Legacy Lua skin HTTP connection failed: Illegal character in URI", 1, true))
local too_large = luajava.newInstance("java.net.URL", "https://fixture/char-overflow"):openConnection()
too_large:setResponseLimitBytes(65536)
local too_large_ok, too_large_error = pcall(function() too_large:getInputStream() end)
assert(not too_large_ok and tostring(too_large_error):find("Legacy Lua skin HTTP read failed: response is too large", 1, true))

for _, probe in ipairs({
  function() return url.denied end,
  function() return connection.denied end,
  function() return reader.denied end,
  function() return url.openConnection({}) end,
  function() return connection.getResponseCode({}) end,
  function() return reader.readLine({}) end,
  function() return luajava.newInstance("java.lang.Runtime", "x") end,
  function() return luajava.newInstance("java.io.BufferedReader", "not-a-reader") end,
}) do
  assert(not pcall(probe), "nonallowlisted legacy HTTP authority must be denied")
end
assert(luajava.newInstance("java.io.InputStreamReader", "passthrough") == "passthrough")
local arbitrary_reader = {}
assert(luajava.newInstance("java.io.BufferedReader", arbitrary_reader) == arbitrary_reader)
return {
  render_http_get = function()
    local value, failure = main_state.http_get("https://fixture/render")
    return value == nil and
           failure == "HTTP is unavailable during gameplay frame callbacks"
  end,
  render_http_get_lines = function()
    local value, failure = main_state.http_get_lines("https://fixture/render-lines")
    return value == nil and
           failure == "HTTP is unavailable during gameplay frame callbacks"
  end,
}
)lua");
    writeText(source / "skin/parts/frame/red/panel.png", "selected");
    writeText(source / "skin/parts/frame/blue/panel.png",
              "random-fallback-must-not-win");
    writeText(source / "skin/parts/frame/folder/placeholder.txt",
              "directory-is-not-a-resource");
    writeText(source / "skin/parts/background/bg.png", "selected-filename");
    writeText(source / "skin/parts/static/logo.png", "ordinary-resource");
    writeText(source / "skin/parts/random/fallback.png",
              "random-fallback-must-not-win");
    writeText(source / "skin/customize/settings/7keys/default.lua",
              "return {marker = 'parent-selected'}\n");
    writeText(source / "skin/io_lines.txt", "one\ntwo\r\nthree\n");
    writeText(source / "skin/long_line.txt", "four\n");
    writeText(source / "skin/io_large_read.txt", "abc");
    writeText(
        source / pathFromUtf8(
                     "skin/\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E/\xE8\xAA\xAD\xE3\x81\xBF\xE8\xBE\xBC\xE3\x81\xBF.txt"),
        "utf8-host-path");
    // Keep the historical oracle source pinned; adapt only this current-host test.
    {
      std::ifstream input(fs::path(ASOBMASHOW_SOURCE_DIR) /
          "tests/fixtures/beatoraja_skin/packages/runtime_contract/skin/"
          "main_state_file_surface.luaskin");
      std::string script{std::istreambuf_iterator<char>(input),
                         std::istreambuf_iterator<char>()};
      const auto replace = [&](std::string_view oldText, std::string_view newText) {
        const auto position = script.find(oldText);
        expect(position != std::string::npos, "current file contract adaptation finds its expectation");
        if (position != std::string::npos) script.replace(position, oldText.size(), newText);
      };
      replace("file_append = true,", "file_append = true, file_delete = true,");
      replace("file_function_count == 8", "file_function_count == 9");
      replace("legacy_entries[1]:match", "legacy_entries[1]:getPath():match");
      replace("legacy_entries[1]:match", "legacy_entries[1]:getPath():match");
      replace("legacy_entries[1]:match", "legacy_entries[1]:getPath():match");
      writeText(source / "skin/main_state_file_surface.luaskin", script);
    }
    writeText(source / "skin/file_surface_source.txt",
              "alpha\n\xED\x95\x9C\xEA\xB8\x80\r\nomega");
    writeText(source / "skin/file_surface_invalid_utf8.txt", "\xFF\n");
    writeText(source / "skin/audio_surface.luaskin", R"lua(
if not skin_config then return {type = 0} end
local expected = {
  audio_play = true,
  audio_loop = true,
  audio_preload = true,
  audio_stop = true,
  audio_dispose = true,
}
local count = 0
for name, value in pairs(main_state) do
  if name:sub(1, 6) == "audio_" then
    assert(expected[name] and type(value) == "function")
    count = count + 1
  end
end
assert(count == 5)

assert(main_state.audio_play("sound.ogg") == true)
assert(main_state.audio_loop("./loop.ogg", 3) == true)
assert(main_state.audio_play("sound.ogg", -1) == true)
assert(main_state.audio_preload("preload.wav") == true)
assert(main_state.audio_stop("sound.ogg") == true)
assert(main_state.audio_stop("sound.ogg") == true)
assert(main_state.audio_dispose("sound.ogg") == true)
assert(main_state.audio_dispose("sound.ogg") == true)
assert(main_state.audio_play("sound.ogg", 0.5) == true)
assert(main_state.audio_play("missing.ogg", 1) == true)
assert(main_state.audio_play("missing.ogg", 1) == true)
assert(main_state.audio_stop("missing.ogg") == true)
assert(main_state.audio_dispose("missing.ogg") == true)
assert(main_state.audio_play("coerce.ogg", true) == true)
assert(main_state.audio_loop("coerce.ogg", "not-a-number") == true)
assert(main_state.audio_play("coerce.ogg", "0.5") == true)
assert(main_state.audio_play("skin/ForeignSkin/secret.ogg", 1) == true)
assert(main_state.audio_preload() == true)
return {
  render_miss = function()
    return main_state.audio_play("render-miss.ogg", 1)
  end,
}
)lua");
    writeText(source / "skin/legacy_input_surface.luaskin", R"lua(
if not skin_config then return {type = 0} end

local function expect_members(value, expected)
  local count = 0
  for name in pairs(value) do
    assert(expected[name], "unexpected member: " .. tostring(name))
    count = count + 1
  end
  local expected_count = 0
  for _ in pairs(expected) do expected_count = expected_count + 1 end
  assert(count == expected_count)
end

local Gdx = luajava.bindClass("com.badlogic.gdx.Gdx")
local Input = luajava.bindClass("com.badlogic.gdx.Input")
local Controllers = luajava.bindClass("com.badlogic.gdx.controllers.Controllers")
local Controller = luajava.bindClass("com.badlogic.gdx.controllers.Controller")
expect_members(Gdx, {graphics = true, input = true})
expect_members(Gdx.graphics, {getWidth = true, getHeight = true})
expect_members(Gdx.input, {isKeyPressed = true, isKeyJustPressed = true, isButtonPressed = true, getX = true, getY = true, getDeltaX = true, getDeltaY = true, justTouched = true})
expect_members(Input, {Keys = true, Buttons = true})
expect_members(Input.Keys, {})
expect_members(Controllers, {getControllers = true})
expect_members(Controller, {})
assert(Gdx.app == nil)
assert(Gdx.graphics:getWidth() == 1920)
assert(Gdx.graphics:getHeight() == 1080)
assert(Input.Keys.A == 29)
assert(Input.Keys.Escape == 131)
assert(Input.Keys.F1 == 244)
assert(Input.Keys["Numpad 0"] == 144)
assert(Input.Keys["Not A Key"] == nil)
assert(Input.Keys.ESCAPE == 131 and Input.Keys.space == 62)
assert(Input.Buttons.LEFT == 0 and Input.Buttons.RIGHT == 1)
assert(Gdx.input:isKeyPressed(Input.Keys.A) == true)
assert(Gdx.input:isKeyPressed(Input.Keys.Escape) == false)
assert(Gdx.input:isKeyPressed(Input.Keys.ANY_KEY) == true)
assert(not Gdx.input:isKeyJustPressed(Input.Keys.A))
assert(Gdx.input:getX() == 0 and Gdx.input:getY() == 0)
assert(Gdx.input:getDeltaX() == 0 and Gdx.input:getDeltaY() == 0)
assert(not Gdx.input:justTouched() and not Gdx.input:isButtonPressed(0))

local controllers = Controllers:getControllers()
expect_members(controllers, {size = true, first = true})
assert(controllers.size == 2)
local first = controllers:first()
expect_members(first, {getName = true, getButton = true})
assert(first:getName() == "Arcade Alpha")
assert(first:getButton(0) == false)
assert(first:getButton(1) == true)
assert(first:getButton(99) == false)

for _, probe in ipairs({
  function() return luajava.bindClass("java.lang.Runtime") end,
  function() return luajava.bindClass("com.badlogic.gdx.graphics.GL20") end,
  function() return luajava.new(Controller) end,
  function() return luajava.new(Gdx) end,
  function() return luajava.new(Input) end,
  function() return luajava.new(Controllers) end,
  function() return luajava.new({}) end,
  function() return luajava.newInstance("com.badlogic.gdx.Gdx") end,
  function() return Gdx.files end,
  function() return Gdx.graphics.density end,
  function() return Gdx.input.getPressure end,
  function() return Input.Peripheral end,
  function() return Controllers.addListener end,
  function() return Controller.getAxis end,
  function() return controllers.get(0) end,
  function() return first.getAxis end,
  function() return Gdx.graphics.getWidth({}) end,
  function() return Gdx.input.isKeyPressed({}, Input.Keys.A) end,
  function() return Controllers.getControllers({}) end,
  function() return controllers.first({}) end,
  function() return first.getName({}) end,
  function() return first.getButton({}, 1) end,
}) do
  assert(not pcall(probe), "nonallowlisted or forged legacy input authority must be denied")
end

return {
  verify_one = function()
    assert(Gdx.graphics:getWidth() == 1280 and Gdx.graphics:getHeight() == 720)
    assert(Gdx.input:isKeyPressed(Input.Keys.A) == false)
    assert(Gdx.input:isKeyPressed(Input.Keys.Escape) == true)
    local current = Controllers:getControllers()
    assert(current.size == 1)
    assert(current:first():getName() == "Solo Pad")
    assert(current:first():getButton(3) == true)
    return true
  end,
  verify_zero = function()
    local current = Controllers:getControllers()
    assert(current.size == 0)
    assert(current:first() == nil)
    return true
  end,
}
)lua");

    const fs::path visible = roots.visiblePackages / package.directoryName;
    fs::create_directories(visible.parent_path());
    fs::copy(source, visible, fs::copy_options::recursive);
    writeText(roots.visiblePackages / "ForeignSkin/secret.txt",
              "must remain outside the selected skin facade\n");
    writeText(roots.visiblePackages / "ForeignSkin/secret.ogg",
              "must not reach the selected skin audio backend\n");

    SkinTreeSnapshotter snapshotter(roots, aliases);
    auto snapshot = snapshotter.snapshot(source, package, {}, {});
    expect(snapshot.prepared.has_value(), "host contract fixture snapshots");
    if (snapshot.prepared) {
      expect(fs::is_regular_file(snapshot.prepared->readView().root() /
                                 "skin/customize/settings/7keys/default.lua"),
             "host contract snapshots the configured entry-parent sibling");
      prepared.emplace(std::move(*snapshot.prepared));
    }
  }

  std::optional<RuntimeHarness>
  create(std::string_view entryName, LuaRuntimePurpose purpose) {
    auto fileSystem = createFileSystem(entryName);
    if (!fileSystem) {
      return std::nullopt;
    }
    LuaSkinFileSystem *borrowed = fileSystem.get();
    auto runtime = LuaSkinRuntime::create(
        {.purpose = purpose, .fileSystem = std::move(fileSystem)});
    expect(runtime.runtime != nullptr, "host contract runtime creates");
    if (!runtime.runtime) {
      return std::nullopt;
    }
    return RuntimeHarness{.runtime = std::move(runtime.runtime),
                          .fileSystem = borrowed};
  }

  std::optional<RuntimeHarness>
  createWithHttp(std::string_view entryName, LuaRuntimePurpose purpose,
                 std::unique_ptr<LuaSkinHttpTransport> httpTransport) {
    auto fileSystem = createFileSystem(entryName);
    if (!fileSystem) {
      return std::nullopt;
    }
    LuaSkinFileSystem *borrowed = fileSystem.get();
    auto runtime = LuaSkinRuntime::create(
        {.purpose = purpose,
         .fileSystem = std::move(fileSystem),
         .httpTransport = std::move(httpTransport)});
    expect(runtime.runtime != nullptr, "HTTP host contract runtime creates");
    if (!runtime.runtime) {
      return std::nullopt;
    }
    return RuntimeHarness{.runtime = std::move(runtime.runtime),
                          .fileSystem = borrowed};
  }

  std::optional<RuntimeHarness>
  createWithAudio(std::string_view entryName, LuaRuntimePurpose purpose,
                  std::shared_ptr<LuaSkinAudioBackend> audioBackend,
                  SkinSafetyPolicy safetyPolicy = SkinSafetyPolicy{}) {
    auto fileSystem = createFileSystem(entryName);
    if (!fileSystem) {
      return std::nullopt;
    }
    LuaSkinFileSystem *borrowed = fileSystem.get();
    auto runtime = LuaSkinRuntime::create(
        {.purpose = purpose,
         .fileSystem = std::move(fileSystem),
         .safetyPolicy = safetyPolicy,
         .audioBackend = std::move(audioBackend)});
    expect(runtime.runtime != nullptr, "audio host contract runtime creates");
    if (!runtime.runtime) {
      return std::nullopt;
    }
    return RuntimeHarness{.runtime = std::move(runtime.runtime),
                          .fileSystem = borrowed};
  }

  std::optional<RuntimeHarness> createWithLegacyInput(
      std::string_view entryName, LuaRuntimePurpose purpose,
      LuaSkinLegacyInputSnapshot snapshot) {
    auto fileSystem = createFileSystem(entryName);
    if (!fileSystem) {
      return std::nullopt;
    }
    LuaSkinFileSystem *borrowed = fileSystem.get();
    auto runtime = LuaSkinRuntime::create(
        {.purpose = purpose,
         .fileSystem = std::move(fileSystem),
         .legacyInputSnapshot = std::move(snapshot)});
    expect(runtime.runtime != nullptr,
           "legacy-input host contract runtime creates");
    if (!runtime.runtime) {
      return std::nullopt;
    }
    return RuntimeHarness{.runtime = std::move(runtime.runtime),
                          .fileSystem = borrowed};
  }

  std::optional<RuntimeHarness>
  createWritable(std::string_view entryName, LuaRuntimePurpose purpose) {
    auto fileSystem = createFileSystem(entryName, true);
    if (!fileSystem) {
      return std::nullopt;
    }
    LuaSkinFileSystem *borrowed = fileSystem.get();
    auto runtime = LuaSkinRuntime::create(
        {.purpose = purpose,
         .fileSystem = std::move(fileSystem),
         // This fixture characterizes captured file-facade behavior, while
         // dedicated runtime tests cover the production callback budgets.
         .safetyPolicy = SkinSafetyPolicy(SkinSafetyLevel::Unrestricted)});
    expect(runtime.runtime != nullptr, "writable host contract runtime creates");
    if (!runtime.runtime) {
      return std::nullopt;
    }
    return RuntimeHarness{.runtime = std::move(runtime.runtime),
                          .fileSystem = borrowed};
  }

  std::unique_ptr<LuaSkinFileSystem>
  createFileSystem(std::string_view entryName, bool allowDataWrites = false) {
    if (!prepared) {
      return {};
    }
    const auto entry = normalizeEntryPath(
        package, "skin/" + std::string(entryName));
    expect(entry.entry.has_value(), "host contract entry normalizes");
    if (!entry.entry) {
      return {};
    }
    auto fileSystem = LuaSkinFileSystem::create(
        {.revision = prepared->readView(),
         .entry = *entry.entry,
         .storageRoots = roots,
         .allowDataWrites = allowDataWrites});
    expect(fileSystem.fileSystem != nullptr,
           "host contract filesystem creates");
    if (!fileSystem.fileSystem) {
      return {};
    }
    return std::move(fileSystem.fileSystem);
  }

  const fs::path &hostRoot() const noexcept { return roots.privateRevisions; }

private:
  TempDirectory temp;
  SkinStorageRoots roots;
  SkinPackageId package;
  AcceptFiles aliases;
  std::optional<PreparedSkinRevision> prepared;
};

HostContractFixture &fixture() {
  static HostContractFixture value;
  return value;
}

BeatorajaSkinConfiguration happyConfiguration() {
  BeatorajaSkinConfiguration configuration;
  configuration.filePaths = {{"Background", "bg.png"}, {"Frame", "red"}};
  configuration.orderedFiles = {
      ConfiguredFile{.name = "Frame",
                     .pattern = "parts/frame/*",
                     .selectedValue = "red"},
      ConfiguredFile{.name = "Background",
                     .pattern = "parts/background/*.png",
                     .selectedValue = "bg.png"}};
  return configuration;
}

class SelectedMainState final : public ISkinFrameState {
public:
  std::int64_t nowMicros = 123456;
  std::uint64_t frameSerial() const noexcept override { return 1; }
  SkinPropertyLookup<bool>
  booleanProperty(const SkinBuiltinPropertySelector &selector) override {
    return (selector.value == decltype(selector.value){170} ||
            selector.value == decltype(selector.value){std::string{"autoplay_on"}})
               ? SkinPropertyLookup<bool>{.value = true, .supported = true}
               : SkinPropertyLookup<bool>{};
  }
  SkinPropertyLookup<std::int64_t>
  integerProperty(const SkinBuiltinPropertySelector &selector,
                  SkinIntegerPropertyDomain domain) override {
    if (selector.value == decltype(selector.value){std::string{"score_rate"}}) {
      return {.value = 1023, .supported = true};
    }
    if (selector.value == decltype(selector.value){12}) {
      return {.value = 9, .supported = true};
    }
    if (selector.value == decltype(selector.value){90}) {
      return {.value = domain == SkinIntegerPropertyDomain::ImageIndex ? 90
                                                                         : 900,
              .supported = true};
    }
    if (selector.value == decltype(selector.value){71}) {
      return {.value = 456, .supported = true};
    }
    if (selector.value ==
        decltype(selector.value){std::string{"lua_gauge_type"}}) {
      return {.value = 3, .supported = true};
    }
    if (selector.value == decltype(selector.value){std::string{"judge:2"}}) {
      return {.value = 7, .supported = true};
    }
    if (selector.value == decltype(selector.value){std::string{"time"}}) {
      return {.value = nowMicros, .supported = true};
    }
    return {};
  }
  SkinPropertyLookup<double>
  floatProperty(const SkinBuiltinPropertySelector &selector,
                SkinFloatPropertyDomain domain) override {
    if (selector.value == decltype(selector.value){std::string{"score_rate"}} &&
        domain == SkinFloatPropertyDomain::FloatValue) return {.value = 91.25, .supported = true};
    if (selector.value == decltype(selector.value){1102} &&
        domain == SkinFloatPropertyDomain::FloatValue) {
      return {.value = 91.25, .supported = true};
    }
    if (selector.value == decltype(selector.value){std::string{"lua_gauge"}}) {
      return {.value = 62.5, .supported = true};
    }
    if (selector.value == decltype(selector.value){19}) {
      return {.value = bgVolume_, .supported = true};
    }
    if (selector.value == decltype(selector.value){18}) {
      return {.value = keyVolume_, .supported = true};
    }
    if (selector.value == decltype(selector.value){17}) {
      return {.value = systemVolume_, .supported = true};
    }
    return {};
  }
  SkinPropertyLookup<std::string_view>
  stringProperty(const SkinBuiltinPropertySelector &selector) override {
    return (selector.value == decltype(selector.value){10} ||
            selector.value == decltype(selector.value){std::string{"title"}})
               ? SkinPropertyLookup<std::string_view>{.value = "title", .supported = true}
               : SkinPropertyLookup<std::string_view>{};
  }
  SkinPropertyLookup<SkinRuntimeOffset> offsetProperty(int id) override {
    return id == 3
               ? SkinPropertyLookup<SkinRuntimeOffset>{.value = {.x = 12, .a = 34},
                                                       .supported = true}
               : SkinPropertyLookup<SkinRuntimeOffset>{};
  }
  std::int64_t timerProperty(const SkinBuiltinPropertySelector &selector) override {
    if (selector.value == decltype(selector.value){10002}) return 54321;
    return customTimer_;
  }
  bool setTimerProperty(int id, std::int64_t value) override {
    if (id < 10'000 || id > 19'999) return false;
    customTimer_ = value;
    return true;
  }
  bool setFloatProperty(int id, double value) override {
    switch (id) {
    case 17: systemVolume_ = value; return true;
    case 18: keyVolume_ = value; return true;
    case 19: bgVolume_ = value; return true;
    default: return false;
    }
  }
  std::span<const SkinProjectedNoteView>
  projectedNotes() const noexcept override { return {}; }
  std::span<const SkinProjectedLongNoteView>
  projectedLongNotes() const noexcept override { return {}; }
  std::span<const SkinProjectedLineView>
  projectedLines() const noexcept override { return {}; }
  SkinGaugeStateView gaugeState() const noexcept override {
    return {.supported = true, .value = 62.5, .gaugeType = 3};
  }
  SkinJudgeStateView judgeState(int) const noexcept override { return {}; }
  SkinNoteExpansionStateView noteExpansionState() const noexcept override {
    return {};
  }

private:
  std::int64_t customTimer_ = std::numeric_limits<std::int64_t>::min();
  double systemVolume_ = 0.5;
  double keyVolume_ = 0.4;
  double bgVolume_ = 0.3;
};

void testExactShapeAndEnabledOptionsPreserveAuthoredDuplicates() {
  auto harness = fixture().create("shape.luaskin",
                                  LuaRuntimePurpose::Validation);
  if (!harness) {
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "shape fixture loads its nil-configuration header");

  BeatorajaSkinConfiguration configuration = happyConfiguration();
  configuration.orderedOptions = {{.name = "First", .value = 7},
                                  {.name = "Second", .value = 11},
                                  {.name = "Third", .value = 7}};
  configuration.options = {{"First", 7}, {"Second", 11}, {"Third", 7}};
  configuration.enabledOptionIds = {7, 11};
  configuration.offsets = {
      {"Authored", {.x = 1, .y = 2, .w = 3, .h = 4, .r = 5, .a = 6}}};

  const auto configured = harness->runtime->loadConfigured(configuration);
  expect(configured.value.has_value() && !configured.failure,
         "skin_config exports exactly five keys and enabled_options mirrors "
         "orderedOptions 1:1 without deduplicating selected IDs");
}

void testGetPathUsesBeatorajaEntryParentPaths() {
  auto harness = fixture().create("get_path.luaskin",
                                  LuaRuntimePurpose::Validation);
  if (!harness) {
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "get_path fixture loads its header");
  auto configuration = happyConfiguration();
  configuration.orderedFiles.push_back(
      {.name = "Theme", .pattern = "parts/theme/bg-*.png",
       .selectedValue = "bg-red.png", .choices = {"bg-red.png", "bg-bg-red.png"}});
  configuration.orderedFiles.push_back(
      {.name = "Legacy", .pattern = "parts/legacy/bg-*.png",
       .selectedValue = "bg-red.png", .choices = {"bg-bg-red.png"}});
  const auto configured = harness->runtime->loadConfigured(configuration);
  expect(configured.value.has_value() && !configured.failure,
         "get_path substitutes the selected value at '*' while preserving "
         "the authored suffix and returns Beatoraja's entry-parent paths");
}

BeatorajaSkinConfiguration deniedConfiguration(int caseId) {
  BeatorajaSkinConfiguration configuration = happyConfiguration();
  configuration.orderedOptions = {{.name = "Case", .value = caseId}};
  configuration.options = {{"Case", caseId}};
  configuration.enabledOptionIds = {caseId};
  switch (caseId) {
  case 2:
    configuration.filePaths = {{"Frame A", "red"}, {"Frame B", "blue"}};
    configuration.orderedFiles = {
        {.name = "Frame A",
         .pattern = "parts/frame/*",
         .selectedValue = "red"},
        {.name = "Frame B",
         .pattern = "parts/frame/*",
         .selectedValue = "blue"}};
    break;
  case 4:
    configuration.filePaths = {{"Host", "passwd"}};
    configuration.orderedFiles = {
        {.name = "Host", .pattern = "/etc/*", .selectedValue = "passwd"}};
    break;
  case 5:
    configuration.filePaths = {{"Escape", "file.png"}};
    configuration.orderedFiles = {
        {.name = "Escape",
         .pattern = "../../outside/*",
         .selectedValue = "file.png"}};
    break;
  case 6:
    configuration.filePaths = {{"Frame", "missing"}};
    configuration.orderedFiles.front().selectedValue = "missing";
    break;
  case 7:
    configuration.filePaths = {{"Frame", "folder"}};
    configuration.orderedFiles.front().selectedValue = "folder";
    break;
  default:
    break;
  }
  return configuration;
}

void testGetPathUsesBeatorajaSourceSemantics() {
  static constexpr std::string_view cases[] = {
      "unconfigured wildcard", "multiple configured patterns",
      "last wildcard substitution", "absolute-looking request",
      "parent traversal", "missing selected resource",
      "non-regular selected resource",
  };
  for (int caseId = 1; caseId <= 7; ++caseId) {
    auto harness = fixture().create("get_path_source_semantics.luaskin",
                                    LuaRuntimePurpose::Validation);
    if (!harness) {
      continue;
    }
    expect(harness->runtime->loadHeader().value.has_value(),
           "get_path source-semantics fixture loads its header");
    const auto configured =
        harness->runtime->loadConfigured(deniedConfiguration(caseId));
    expect(configured.value.has_value() && !configured.failure,
           cases[caseId - 1]);
  }
}

void testCapturedGetPathRemainsAvailableAtRenderTransition() {
  auto harness = fixture().create("captured_get_path.luaskin",
                                  LuaRuntimePurpose::Gameplay);
  if (!harness) {
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "captured get_path fixture loads its header");
  auto configured =
      harness->runtime->loadConfigured(happyConfiguration());
  expect(configured.value.has_value(), "captured get_path fixture configures");
  if (!configured.value) {
    return;
  }
  const auto callback = configured.value->callbackNamed("after_render");
  expect(callback.has_value(), "configured table retains captured get_path");
  if (!callback) {
    return;
  }
  expect(harness->runtime->enterRenderPhase().ok &&
             harness->runtime->beginFrame(1).ok,
         "captured get_path fixture reaches render");
  const auto path = harness->runtime->invoke(*callback, {});
  expect(path.value.has_value() && !path.failure,
         "captured get_path closure remains available after render transition");
  const auto counters = harness->fileSystem->activityCounters();
  expect(counters.renderReadsDenied == 0 &&
             counters.renderReadsPerformed == 0,
         "captured get_path performs no render file access");
}

void testGetPathCanLoadAnEntryParentSibling() {
  auto harness = fixture().create("system/get_path_parent_dofile.luaskin",
                                  LuaRuntimePurpose::Validation);
  if (!harness) {
    return;
  }
  const fs::path sibling =
      harness->fileSystem->skinDirectory() /
      "../customize/settings/7keys/default.lua";
  expect(fs::is_regular_file(sibling),
         "entry-parent sibling exists from the selected Lua directory");
  expect(harness->runtime->loadHeader().value.has_value(),
         "entry-parent sibling fixture loads its header");
  const auto configured = harness->runtime->loadConfigured(happyConfiguration());
  if (!configured.value && configured.failure) {
    std::cerr << "entry-parent sibling diagnostic: "
              << configured.failure->code << ": "
              << configured.failure->message << '\n';
  }
  expect(configured.value.has_value() && !configured.failure,
         "get_path preserves Beatoraja's selected-package sibling path for dofile");
}

void testUnknownDirectMainStateLookupsReturnDefaults() {
  auto harness = fixture().create("main_state_lookup_defaults.luaskin",
                                  LuaRuntimePurpose::Validation);
  if (!harness) {
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "main-state lookup fixture loads with an empty header module");
  SelectedMainState frame;
  harness->runtime->setFrameState(&frame);
  const auto configured =
      harness->runtime->loadConfigured(happyConfiguration());
  expect(configured.value.has_value() && !configured.failure,
         "unknown direct property-factory lookups return current upstream typed defaults");
}

void testSelectedMainStateSurfaceUsesBoundConfiguredState() {
  auto harness = fixture().create("main_state_selected_surface.luaskin",
                                  LuaRuntimePurpose::Gameplay);
  if (!harness) {
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "selected main-state surface keeps the header module empty");
  SelectedMainState state;
  harness->runtime->setFrameState(&state);
  expect(harness->runtime->setLegacyInputSnapshot(
             {.pressedKeys = {29}}),
         "selected main-state surface publishes current legacy input");
  const auto configured = harness->runtime->loadConfigured(happyConfiguration());
  expect(configured.value.has_value() && !configured.failure,
         "selected main-state surface reads the bound configured state");
  harness->runtime->setFrameState(nullptr);
}

void testUpdatedFileFacadeAndDeletion() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin", true);
  if (!fileSystem) return;
  const fs::path root = fileSystem->skinDirectory();
  writeText(root / "updated-files/child.txt", "keep");
  fs::create_directories(root / "updated-files/folder");
  fs::create_symlink("child.txt", root / "updated-files/link");
  fs::create_symlink("missing", root / "updated-files/dangling");
  lua_State *state = luaL_newstate();
  luaL_openlibs(state);
  {
    auto modules = LuaSkinHostModules::create(state, {.fileSystem = fileSystem.get()});
    expect(modules.modules && !modules.modules->enableStateAccessors(),
           "updated file contract installs host accessors");
    const auto run = [&](const char *script, std::string_view message) {
      const int status = luaL_dostring(state, script);
      if (status != 0) { std::cerr << lua_tostring(state, -1) << '\n'; lua_pop(state, 1); }
      expect(status == 0, message);
    };
    run(R"lua(
local File = luajava.bindClass("java.io.File")
updated = luajava.newInstance("java.io.File", "updated-files/./folder/..")
assert(updated:isDirectory() and not updated:isFile())
assert(updated:getName() == "updated-files")
assert(tostring(updated) == updated:getPath())
assert(luajava.new(File, updated:getPath()):isDirectory())
local entries = assert(updated:listFiles())
assert(#entries == 2)
for _, entry in ipairs(entries) do
  assert(type(entry) == "table")
  if entry:getName() == "child.txt" then
    assert(entry:isFile() and not entry:isDirectory())
  else assert(entry:getName() == "folder" and entry:isDirectory()) end
end
local missing = luajava.new(File, "updated-files/missing")
assert(not missing:isFile() and not missing:isDirectory() and missing:listFiles() == nil)
assert(missing:mkdir() and not missing:mkdir())
assert(not pcall(luajava.newInstance, "java.io.File", "updated-files/link"))
assert(not pcall(luajava.new, File, "updated-files/dangling"))
saved = luajava.new(File, "updated-files/folder")
)lua", "83574048 File facades expose normalized paths, types and File-valued lists excluding links");
    fs::remove(root / "updated-files/folder");
    fs::create_directory_symlink(root / "updated-files/missing", root / "updated-files/folder");
    run(R"lua(
assert(not pcall(function() return saved:isDirectory() end))
assert(not pcall(function() return saved:isFile() end))
assert(saved:listFiles() == nil and saved:mkdir() == false)
local m = require("main_state")
assert(not m.file_delete("updated-files/folder"))
assert(not m.file_delete("updated-files/link"))
assert(not m.file_delete("updated-files/dangling"))
assert(not m.file_delete("updated-files/missing"))
assert(not m.file_delete("../../outside"))
assert(m.file_delete("updated-files/child.txt"))
assert(not m.file_delete("updated-files/child.txt"))
)lua", "mutable File paths are revalidated and deletion removes only regular files");
    expect(!fs::exists(root / "updated-files/child.txt") &&
               fs::is_symlink(root / "updated-files/link") &&
               fs::is_directory(root / "updated-files/missing"),
           "deletion preserves links and directories");
    fs::create_directories(root / "updated-many");
    for (int i = 0; i < 4096; ++i) writeText(root / "updated-many" / std::to_string(i), "");
    run("many = luajava.newInstance('java.io.File', 'updated-many'); assert(#many:listFiles() == 4096)",
        "File lists admit exactly 4096 children");
    writeText(root / "updated-many/overflow", "");
    run("assert(many:listFiles() == nil)", "File lists reject more than 4096 children without partial results");
  }
  lua_close(state);
  fs::remove_all(root / "updated-many");
  fs::remove_all(root / "updated-files");
}

void testPinnedMainStateFileSurfaceAndClosedLegacyFileFacade() {
  auto harness = fixture().createWritable("main_state_file_surface.luaskin",
                                          LuaRuntimePurpose::Gameplay);
  if (!harness) {
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "file-surface fixture sees an empty header main_state module");
  auto configured = harness->runtime->loadConfigured(happyConfiguration());
  if (!configured.value && configured.failure) {
    std::cerr << "main-state file surface diagnostic: "
              << configured.failure->code << ": "
              << configured.failure->message << '\n';
  }
  expect(configured.value.has_value() && !configured.failure,
         "the updated file functions and closed File facade execute");
  if (!configured.value) {
    return;
  }
  const auto callback = configured.value->callbackNamed("after_render");
  expect(callback.has_value(), "file-surface fixture retains its render callback");
  if (!callback) {
    return;
  }
  expect(harness->runtime->enterRenderPhase().ok &&
             harness->runtime->beginFrame(1).ok,
         "file-surface fixture enters render");
  const auto rendered = harness->runtime->invoke(*callback, {});
  const auto *lineCount = rendered.value
                              ? std::get_if<std::int64_t>(&*rendered.value)
                              : nullptr;
  expect(!rendered.failure && lineCount != nullptr && *lineCount == 0,
         "captured file functions retain pinned behavior during render");
}

void testPinnedBoundedHttpAndClosedLegacyReaderFacade() {
  auto state = std::make_shared<FakeHttpState>();
  {
    auto harness = fixture().createWithHttp(
        "http_surface.luaskin", LuaRuntimePurpose::Gameplay,
        std::make_unique<FakeHttpTransport>(state));
    if (!harness) {
      return;
    }
    expect(!state->destroyed,
           "HTTP transport remains owned for the Lua session lifetime");
    expect(harness->runtime->loadHeader().value.has_value(),
           "HTTP fixture sees an empty header main_state module");
    const auto configured =
        harness->runtime->loadConfigured(happyConfiguration());
    if (!configured.value && configured.failure) {
      std::cerr << "HTTP surface diagnostic: " << configured.failure->code
                << ": " << configured.failure->message << '\n';
    }
    expect(configured.value.has_value() && !configured.failure,
           "bounded modern HTTP and closed legacy URL/reader facades execute");

    const auto callsFor = [&](std::string_view url) {
      return static_cast<int>(std::ranges::count_if(
          state->calls, [&](const FakeHttpCall &call) {
            return call.url == url;
          }));
    };
    const auto timeoutFor = [&](std::string_view url) {
      const auto found = std::ranges::find_if(
          state->calls,
          [&](const FakeHttpCall &call) { return call.url == url; });
      return found != state->calls.end() ? found->timeoutMilliseconds : -1;
    };
    const auto callFor = [&](std::string_view url) -> const FakeHttpCall * {
      const auto found = std::ranges::find_if(
          state->calls,
          [&](const FakeHttpCall &call) { return call.url == url; });
      return found != state->calls.end() ? &*found : nullptr;
    };
    expect(timeoutFor("https://fixture/utf8") == 1000,
           "modern HTTP uses the pinned default timeout");
    expect(timeoutFor("https://fixture/timeout-low") == 1 &&
               timeoutFor("https://fixture/timeout-high") == 5000,
           "modern HTTP clamps timeout to one through five thousand milliseconds");
    expect(timeoutFor("https://fixture/legacy") == 1 &&
               timeoutFor("https://fixture/default") == 1000 &&
               timeoutFor("https://fixture/maximum") == 5000,
           "legacy HTTP uses the same pinned default and clamped timeout");
    expect(callsFor("https://fixture/legacy") == 1,
           "legacy connect, response, and reader access share one GET");
    const FakeHttpCall *legacy = callFor("https://fixture/legacy");
    expect(legacy != nullptr && legacy->connects == 1 &&
               legacy->responses == 1 && legacy->reads == 1 &&
               legacy->disconnects == 1 && legacy->limits.maximumBytes == 2 * 1048576,
           "legacy HTTP preserves idempotent connection, response, read, and "
           "disconnect stages");
    const FakeHttpCall *responseFailure =
        callFor("https://fixture/response-error");
    const FakeHttpCall *readFailure = callFor("https://fixture/read-error");
    expect(responseFailure != nullptr && responseFailure->connects == 1 &&
               responseFailure->responses == 1 &&
               responseFailure->reads == 0 &&
               responseFailure->disconnects == 1 && readFailure != nullptr &&
               readFailure->connects == 1 && readFailure->responses == 1 &&
               readFailure->reads == 1 && readFailure->disconnects == 1,
           "modern HTTP stops at the failing stage and disconnects exactly once");
    expect(callsFor("file:///tmp/denied") == 0 &&
               callsFor("https://fixture/bad-method") == 0 &&
               callsFor("http://bad host/x") == 0,
           "denied schemes, malformed URIs, and methods never reach the transport");
    expect(std::ranges::all_of(state->calls, [](const FakeHttpCall &call) {
             return call.limits.maximumBytes >= 1 &&
                    call.limits.maximumBytes <= LuaSkinHttpClient::maximumBytes;
           }),
           "every transport call receives the pinned response bounds");
    const auto renderGet =
        configured.value
            ? configured.value->callbackNamed("render_http_get")
            : std::nullopt;
    const auto renderGetLines =
        configured.value
            ? configured.value->callbackNamed("render_http_get_lines")
            : std::nullopt;
    const std::size_t callsBeforeRender = state->calls.size();
    expect(renderGet.has_value() && renderGetLines.has_value() &&
               harness->runtime->enterRenderPhase().ok &&
               harness->runtime->beginFrame(1).ok,
           "HTTP fixture retains its render-frame rejection probes");
    if (renderGet && renderGetLines) {
      const auto getResult = harness->runtime->invoke(*renderGet, {});
      const auto linesResult = harness->runtime->invoke(*renderGetLines, {});
      expect(getResult.value == std::optional<LuaScalar>{true} &&
                 !getResult.failure &&
                 linesResult.value == std::optional<LuaScalar>{true} &&
                 !linesResult.failure && state->calls.size() == callsBeforeRender,
             "synchronous modern HTTP fails before transport during frame callbacks");
    }
  }
  expect(state->destroyed,
         "HTTP transport is destroyed with its owning Lua session");
}

void testPinnedAudioSurfaceOwnsResolvedBackendIdentities() {
  auto state = std::make_shared<FakeAudioState>();
  {
    auto harness = fixture().createWithAudio(
        "audio_surface.luaskin", LuaRuntimePurpose::Gameplay,
        std::make_shared<FakeAudioBackend>(state));
    if (!harness) {
      return;
    }
    expect(harness->runtime->loadHeader().value.has_value(),
           "audio fixture sees an empty header main_state module");
    const auto configured =
        harness->runtime->loadConfigured(happyConfiguration());
    if (!configured.value && configured.failure) {
      std::cerr << "audio surface diagnostic: " << configured.failure->code
                << ": " << configured.failure->message << '\n';
    }
    expect(configured.value.has_value() && !configured.failure,
           "all five pinned audio functions execute and return true");
    const auto renderMiss = configured.value
                                ? configured.value->callbackNamed("render_miss")
                                : std::nullopt;
    expect(renderMiss.has_value() && harness->runtime->enterRenderPhase().ok &&
               harness->runtime->beginFrame(1).ok,
           "audio fixture retains its render-time miss probe");
    if (renderMiss) {
      const auto invoked = harness->runtime->invoke(*renderMiss, {});
      expect(invoked.value == std::optional<LuaScalar>{true} &&
                 !invoked.failure && state->loads.size() == 8,
             "render-time unknown audio fails closed without synchronous backend load");
    }
    expect(state->loads.size() == 8 &&
               state->loads[0].ends_with("/skin/sound.ogg") &&
               state->loads[1].ends_with("/skin/loop.ogg") &&
               state->loads[2].ends_with("/skin/preload.wav") &&
               state->loads[3].ends_with("/skin/sound.ogg") &&
               state->loads[4].ends_with("/skin/missing.ogg") &&
               state->loads[5].ends_with("/skin/coerce.ogg") &&
               state->loads[6].ends_with(
                   "/HostContract/skin/skin/ForeignSkin/secret.ogg") &&
               state->loads[7].ends_with("/skin/nil") &&
               state->loads[6].find("/visible/ForeignSkin/") ==
                   std::string::npos,
           "audio paths use the selected-skin resolver, successful dispose "
           "permits reload, cache misses, and cannot reach a real sibling package");
    expect(state->plays.size() == 10 &&
               state->plays[0] == FakeAudioPlayCall{
                                      .identity = {.value = 1},
                                      .volume = 0.25F,
                                      .loop = false} &&
               state->plays[1] == FakeAudioPlayCall{
                                      .identity = {.value = 2},
                                      .volume = 0.5F,
                                      .loop = true} &&
               state->plays[2] == FakeAudioPlayCall{
                                      .identity = {.value = 1},
                                      .volume = 0.0F,
                                      .loop = false} &&
               state->plays[3] == FakeAudioPlayCall{
                                      .identity = {.value = 3},
                                      .volume = 0.0F,
                                      .loop = false} &&
               state->plays[4] == FakeAudioPlayCall{
                                      .identity = {.value = 4},
                                      .volume = 0.125F,
                                      .loop = false} &&
               state->plays[5] == FakeAudioPlayCall{
                                      .identity = {.value = 5},
                                      .volume = 0.0F,
                                      .loop = false} &&
               state->plays[6] == FakeAudioPlayCall{
                                      .identity = {.value = 5},
                                      .volume = 0.0F,
                                      .loop = true} &&
               state->plays[7] == FakeAudioPlayCall{
                                      .identity = {.value = 5},
                                      .volume = 0.125F,
                                      .loop = false} &&
               state->plays[8] == FakeAudioPlayCall{
                                      .identity = {.value = 6},
                                      .volume = 0.25F,
                                      .loop = false} &&
               state->plays[9] == FakeAudioPlayCall{
                                      .identity = {.value = 7},
                                      .volume = 0.0F,
                                      .loop = false},
           "play, loop, default/clamped/scaled volume, and silent preload "
           "match the pinned backend calls including LuaJ coercion");
    expect(state->stops ==
               std::vector<LuaSkinAudioIdentity>{{.value = 1}, {.value = 1}},
           "repeated stops address the retained backend identity");
    expect(state->disposals ==
               std::vector<LuaSkinAudioIdentity>{{.value = 1}},
           "explicit repeated dispose releases a loaded identity once");
  }
  std::ranges::sort(state->disposals);
  expect(state->disposals ==
                 std::vector<LuaSkinAudioIdentity>{{.value = 1},
                                                   {.value = 2},
                                                   {.value = 3},
                                                   {.value = 4},
                                                   {.value = 5},
                                                   {.value = 6},
                                                   {.value = 7}} &&
             state->destroyed,
         "Lua session teardown disposes every remaining identity exactly once "
         "before releasing the backend");

  auto compatibilityState = std::make_shared<FakeAudioState>();
  auto compatibility = fixture().createWithAudio(
      "audio_surface.luaskin", LuaRuntimePurpose::Gameplay,
      std::make_shared<FakeAudioBackend>(compatibilityState),
      SkinSafetyPolicy{SkinSafetyLevel::Unrestricted});
  if (!compatibility) {
    return;
  }
  expect(compatibility->runtime->loadHeader().value.has_value(),
         "Beatoraja-compatible audio fixture loads its header");
  const auto configured =
      compatibility->runtime->loadConfigured(happyConfiguration());
  const auto renderMiss = configured.value
                              ? configured.value->callbackNamed("render_miss")
                              : std::nullopt;
  expect(renderMiss && compatibility->runtime->enterRenderPhase().ok &&
             compatibility->runtime->beginFrame(1).ok,
         "Beatoraja-compatible audio fixture reaches its render callback");
  if (renderMiss) {
    const auto invoked = compatibility->runtime->invoke(*renderMiss, {});
    expect(invoked.value == std::optional<LuaScalar>{true} &&
               !invoked.failure && compatibilityState->loads.size() == 9 &&
               compatibilityState->loads.back().ends_with(
                   "/skin/render-miss.ogg"),
           "Beatoraja-compatible audio loads a path first referenced during "
           "render instead of applying a host preload-only gate");
  }
}

void testAudioHostBoundsIdentitiesAndHonorsSessionCancellation() {
  auto fileSystem = fixture().createFileSystem("audio_surface.luaskin");
  auto state = std::make_shared<FakeAudioState>();
  if (!fileSystem) {
    expect(false, "audio quota fixture creates a filesystem");
    return;
  }
  LuaSkinAudioHost bounded(
      *fileSystem, std::make_shared<FakeAudioBackend>(state), {},
      {.maximumIdentities = 2});
  expect(bounded.play("one.ogg", 1.0F, false).ok() &&
             bounded.play("two.ogg", 1.0F, false).ok() &&
             !bounded.play("three.ogg", 1.0F, false).ok() &&
             state->loads.size() == 2,
         "audio identity quota fails closed before a third backend load");

  std::stop_source cancelled;
  cancelled.request_stop();
  auto cancelledState = std::make_shared<FakeAudioState>();
  LuaSkinAudioHost stopped(*fileSystem,
                           std::make_shared<FakeAudioBackend>(cancelledState),
                           cancelled.get_token());
  expect(stopped.play("cancelled.ogg", 1.0F, false).ok() &&
             cancelledState->loads.empty(),
         "cancelled sessions cache an audio miss without entering the decoder backend");
}

void testAudioHostSuspendsAndRestoresActivePlayback() {
  auto fileSystem = fixture().createFileSystem("audio_surface.luaskin");
  auto state = std::make_shared<FakeAudioState>();
  if (!fileSystem) {
    expect(false, "audio suspension fixture creates a filesystem");
    return;
  }
  LuaSkinAudioHost host(*fileSystem,
                        std::make_shared<FakeAudioBackend>(state));
  expect(host.play("one.ogg", 0.5F, false).ok() &&
             host.play("loop.ogg", 2.0F, true).ok() &&
             host.preload("preload.ogg").ok(),
         "audio suspension fixture establishes play, loop, and preload state");

  host.suspend();
  host.suspend();
  expect(state->stops.size() == 2 &&
             std::ranges::count(state->stops,
                                LuaSkinAudioIdentity{.value = 1}) == 1 &&
             std::ranges::count(state->stops,
                                LuaSkinAudioIdentity{.value = 2}) == 1,
         "suspending a skin stops each active playback exactly once and does "
         "not treat preload as active playback");

  host.resume();
  host.resume();
  const FakeAudioPlayCall resumedOne{
      .identity = {.value = 1}, .volume = 0.125F, .loop = false};
  const FakeAudioPlayCall resumedLoop{
      .identity = {.value = 2}, .volume = 0.5F, .loop = true};
  expect(state->plays.size() == 4 &&
             std::ranges::count(state->plays, resumedOne) == 1 &&
             std::ranges::count(state->plays, resumedLoop) == 2,
         "resuming a skin restores only authored loops with current "
         "system-volume scaling and never replays a completed one-shot");

  host.suspend();
  expect(host.stop("one.ogg").ok() && host.dispose("loop.ogg").ok(),
         "stopped and disposed playback can be changed while suspended");
  host.resume();
  expect(state->plays.size() == 4,
         "stopped and disposed playback is not restarted on resume");
}

void testPinnedLegacyInputSurfaceUsesImmutableSnapshots() {
  LuaSkinLegacyInputSnapshot initial{
      .drawableWidth = 1920,
      .drawableHeight = 1080,
      .pressedKeys = {29},
      .controllers = {
          {.name = "Arcade Alpha", .pressedButtons = {1}},
          {.name = "Arcade Beta", .pressedButtons = {0, 4}},
      }};
  auto harness = fixture().createWithLegacyInput(
      "legacy_input_surface.luaskin", LuaRuntimePurpose::Gameplay,
      std::move(initial));
  if (!harness) {
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "legacy-input fixture sees an empty header facade");
  auto configured = harness->runtime->loadConfigured(happyConfiguration());
  if (!configured.value && configured.failure) {
    std::cerr << "legacy-input surface diagnostic: "
              << configured.failure->code << ": "
              << configured.failure->message << '\n';
  }
  expect(configured.value.has_value() && !configured.failure,
         "the exact pinned Gdx, Input, Controllers, and Controller facade executes");
  if (!configured.value) {
    return;
  }

  const auto verifyOne = configured.value->callbackNamed("verify_one");
  const auto verifyZero = configured.value->callbackNamed("verify_zero");
  expect(verifyOne.has_value() && verifyZero.has_value(),
         "legacy-input fixture retains its snapshot probes");
  if (!verifyOne || !verifyZero) {
    return;
  }
  expect(harness->runtime->enterRenderPhase().ok &&
             harness->runtime->beginFrame(1).ok,
         "legacy-input fixture enters an active render frame");
  LuaSkinLegacyInputGeneration oneController;
  oneController.drawableWidth = 1280;
  oneController.drawableHeight = 720;
  oneController.pressedGdxKeys.set(131);
  oneController.controllerCount = 1;
  oneController.controllers[0].setName("Solo Pad");
  oneController.controllers[0].pressedButtons.set(3);
  harness->runtime->setLegacyInputGeneration(oneController);
  const auto one = harness->runtime->invoke(*verifyOne, {});
  expect(one.value == std::optional<LuaScalar>{true} && !one.failure,
         "one-controller snapshot replaces the prior immutable snapshot");

  harness->runtime->setLegacyInputGeneration({});
  const auto zero = harness->runtime->invoke(*verifyZero, {});
  expect(zero.value == std::optional<LuaScalar>{true} && !zero.failure,
         "zero-controller snapshot returns size zero and nil first");
}

void testLegacyInputGenerationPublicationIsBoundedAndNeverStale() {
  static_assert(noexcept(std::declval<LuaSkinLegacyInputHost &>().publish(
      std::declval<LuaSkinLegacyInputGeneration>())));
  LuaSkinLegacyInputHost host;
  LuaSkinLegacyInputGeneration populated;
  populated.controllerCount = input::kLegacyInputMaximumControllers + 10;
  populated.pressedGdxKeys.set(29);
  populated.controllers[0].setName(std::string(300, 'x'));
  populated.controllers[0].pressedButtons.set(255);
  host.publish(populated);
  expect(host.controllerCount() == input::kLegacyInputMaximumControllers &&
             host.isKeyPressed(29) &&
             host.controllerName(0).size() ==
                 input::kLegacyInputControllerNameBytes &&
             host.controllerButtonPressed(0, 255),
         "fixed legacy input publication clamps controller/name/button storage");
  host.publish(LuaSkinLegacyInputGeneration{});
  expect(host.controllerCount() == 0 && !host.isKeyPressed(29),
         "allocation-free empty publication replaces state instead of exposing a stale generation");
}

void testIoLinesUsesTheVirtualSkinFileSystem() {
  auto harness = fixture().create("io_lines.luaskin",
                                  LuaRuntimePurpose::Validation);
  if (!harness) {
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "io.lines fixture loads its header");
  const auto configured = harness->runtime->loadConfigured(happyConfiguration());
  expect(configured.value.has_value() && !configured.failure,
         "io.lines opens and iterates a virtual skin file");
}

void testIoReadClampsHugeRequestedCountToAvailableBytes() {
  auto harness =
      fixture().create("io_large_read.luaskin", LuaRuntimePurpose::Validation);
  if (!harness) {
    expect(false, "large io.read fixture creates a Lua runtime");
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "large io.read fixture loads its header");
  const auto configured =
      harness->runtime->loadConfigured(happyConfiguration());
  expect(configured.value.has_value() && !configured.failure,
         "io.read returns a file tail for a huge requested count");
}

void testIoOpenReadsUtf8NamedSkinFiles() {
  auto harness =
      fixture().create("io_utf8_path.luaskin", LuaRuntimePurpose::Validation);
  if (!harness) {
    expect(false, "UTF-8 io.open fixture creates a Lua runtime");
    return;
  }
  expect(harness->runtime->loadHeader().value.has_value(),
         "UTF-8 io.open fixture loads its header");
  const auto configured =
      harness->runtime->loadConfigured(happyConfiguration());
  expect(configured.value.has_value() && !configured.failure,
         "io.open reads a UTF-8-named file from the selected skin package");
}

void testLuaHostCapsModulePathExpansionBeforeAllocatingCandidate() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin");
  if (!fileSystem) {
    expect(false, "module path budget fixture creates a filesystem");
    return;
  }
  lua_State *state = luaL_newstate();
  if (state == nullptr) {
    expect(false, "module path budget fixture creates a Lua state");
    return;
  }
  luaL_openlibs(state);
  {
    auto modules = LuaSkinHostModules::create(
        state, {.fileSystem = fileSystem.get(), .maximumSourceBytes = 64});
    expect(modules.modules != nullptr,
           "module path budget fixture installs the Lua host");
    if (modules.modules) {
      const int status = luaL_dostring(state, R"lua(
package.path = string.rep("?", 32)
local ok, message = pcall(require, "abcd")
assert(not ok)
assert(tostring(message):find("module path expansion exceeds Lua runtime storage budget", 1, true))
)lua");
      expect(status == 0,
             "require rejects an oversized substituted module path before allocation");
      if (status != 0) {
        lua_pop(state, 1);
      }
    }
  }
  lua_close(state);
}

void testLuaHostBoundsModuleSearchTemplateIterations() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin");
  if (!fileSystem) {
    expect(false, "module path iteration fixture creates a filesystem");
    return;
  }
  lua_State *state = luaL_newstate();
  if (state == nullptr) {
    expect(false, "module path iteration fixture creates a Lua state");
    return;
  }
  luaL_openlibs(state);
  {
    auto modules = LuaSkinHostModules::create(
        state, {.fileSystem = fileSystem.get(),
                .maximumSourceBytes = 1024,
                .maximumModuleSearchTemplates = 2});
    expect(modules.modules != nullptr,
           "module path iteration fixture installs the Lua host");
    if (modules.modules) {
      const int status = luaL_dostring(state, R"lua(
package.path = "?.lua;?.lua;?.lua"
local ok, message = pcall(require, "missing")
assert(not ok)
assert(tostring(message):find("module path search exceeds Lua runtime storage budget", 1, true))
)lua");
      expect(status == 0,
             "require bounds repeated missing module templates before host I/O grows unbounded");
      if (status != 0) {
        lua_pop(state, 1);
      }
    }
  }
  lua_close(state);
}

void testLuaHostCapsLineReadsBeforeGrowingHostStrings() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin");
  if (!fileSystem) {
    expect(false, "line read budget fixture creates a filesystem");
    return;
  }
  lua_State *state = luaL_newstate();
  if (state == nullptr) {
    expect(false, "line read budget fixture creates a Lua state");
    return;
  }
  luaL_openlibs(state);
  {
    auto modules = LuaSkinHostModules::create(
        state, {.fileSystem = fileSystem.get(), .maximumSourceBytes = 3});
    expect(modules.modules != nullptr,
           "line read budget fixture installs the Lua host");
    if (modules.modules) {
      const int status = luaL_dostring(state, R"lua(
local handle = assert(io.open("long_line.txt", "rb"))
local ok, message = pcall(function() return handle:read("*l") end)
assert(not ok)
assert(tostring(message):find("Lua skin file line exceeds runtime storage budget", 1, true))
local iterator = io.lines("long_line.txt")
local iterated, iteratorMessage = pcall(iterator)
assert(not iterated)
assert(tostring(iteratorMessage):find("Lua skin file line exceeds runtime storage budget", 1, true))
)lua");
      expect(status == 0,
             "file:read('*l') rejects an oversized line before host allocation");
      if (status != 0) {
        lua_pop(state, 1);
      }
    }
  }
  lua_close(state);
}

void testLuaSeekArithmeticClampsOrRejectsWithoutOverflow() {
  const auto clamped = skin::lua_file_io::checkedSeekPosition(
      0, std::numeric_limits<std::int64_t>::min());
  const auto ordinary = skin::lua_file_io::checkedSeekPosition(12, -4);
  const auto overflow = skin::lua_file_io::checkedSeekPosition(
      std::numeric_limits<std::streamoff>::max(), 1);

  expect(clamped.has_value() && *clamped == 0,
         "Lua seek clamps its minimum signed offset at file position zero");
  expect(ordinary.has_value() && *ordinary == 8,
         "Lua seek retains ordinary negative offsets");
  expect(!overflow.has_value(),
         "Lua seek rejects an unrepresentable positive stream position");
}

void testLuaHostPhysicalPathsPreserveUtf8Bytes() {
  constexpr std::string_view authoredPath =
      "skin/\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E/\xE8\xAA\xAD\xE3\x81\xBF\xE8\xBE\xBC\xE3\x81\xBF.txt";
  const fs::path physicalPath = skin::pathFromUtf8(authoredPath);
  const std::u8string roundTripped = physicalPath.generic_u8string();
  const std::string actual{reinterpret_cast<const char *>(roundTripped.data()),
                           roundTripped.size()};
  expect(actual == authoredPath,
         "Lua host I/O preserves UTF-8 virtual path bytes when constructing a physical path");
}

struct FailingLuaAllocator {
  lua_Alloc original = nullptr;
  void *context = nullptr;
  std::atomic_bool reject = false;
  std::size_t minimumBytes = 1;
  std::atomic_int failures = 0;

  static void *allocate(void *opaque, void *memory, std::size_t oldSize,
                        std::size_t newSize) {
    auto &self = *static_cast<FailingLuaAllocator *>(opaque);
    if (newSize >= self.minimumBytes && self.reject.load()) {
      ++self.failures;
      return nullptr;
    }
    return self.original(self.context, memory, oldSize, newSize);
  }
};

void testHttpLuaAllocationFailureCanRecover() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin");
  lua_State *state = luaL_newstate();
  if (!fileSystem || !state) {
    expect(false, "HTTP allocation fixture creates");
    if (state) lua_close(state);
    return;
  }
  luaL_openlibs(state);
  FailingLuaAllocator allocator;
  allocator.original = lua_getallocf(state, &allocator.context);
  lua_setallocf(state, FailingLuaAllocator::allocate, &allocator);
  auto calls = std::make_shared<FakeHttpState>();
  FakeHttpTransport transport(calls);
  {
    auto modules = LuaSkinHostModules::create(
        state, {.fileSystem = fileSystem.get(), .httpTransport = &transport});
    expect(modules.modules && !modules.modules->enableStateAccessors(),
           "HTTP allocation fixture installs modules");
    if (modules.modules) {
      for (const char *expression : {
               "return main_state.http_get('https://fixture/line-limit')",
               "return main_state.http_get_lines('https://fixture/line-limit')",
               "return luajava.newInstance('java.net.URL', 'https://fixture/line-limit'):openConnection():getInputStream()"}) {
        expect(luaL_loadstring(state, expression) == 0, "allocation probe compiles before failure injection");
        allocator.failures = 0;
        calls->onRead = [&] { allocator.reject = true; };
        const int status = lua_pcall(state, 0, LUA_MULTRET, 0);
        allocator.reject = false;
        calls->onRead = {};
        expect(status != 0 && allocator.failures > 0,
               "HTTP result marshalling propagates allocation failure through a protected boundary");
        lua_settop(state, 0);
        lua_gc(state, LUA_GCCOLLECT, 0);
        expect(luaL_dostring(state, "assert(main_state.http_get('https://fixture/default') == 'ok')") == 0,
               "HTTP host remains usable after result allocation failure");
      }
      // Small pending tables remain allocatable; the completed 1025-line array
      // fails after the native result is consumed, inside its protected writer.
      allocator.minimumBytes = 1024;
      expect(luaL_dostring(state,
          "request_id = assert(main_state.http_get_async('https://fixture/line-limit')); function poll_result() return main_state.http_poll(request_id) end") == 0,
          "async allocation probe starts");
      allocator.failures = 0;
      allocator.reject = true;
      int status = 0;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (status == 0 && std::chrono::steady_clock::now() < deadline) {
        lua_getglobal(state, "poll_result");
        status = lua_pcall(state, 0, 1, 0);
        if (status == 0) lua_pop(state, 1);
        std::this_thread::yield();
      }
      allocator.reject = false;
      expect(status != 0 && allocator.failures > 0, "async consumed-result marshalling handles Lua allocation failure");
      lua_settop(state, 0);
      lua_gc(state, LUA_GCCOLLECT, 0);
      expect(luaL_dostring(state, "assert(main_state.http_poll(request_id).status == 'failed')") == 0,
             "failed Lua allocation does not retain an already-consumed async result");
    }
  }
  lua_close(state);
}

void testRuntimeExternalActionsAndAsyncHttpSurface() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin", true);
  lua_State *state = luaL_newstate();
  if (!fileSystem || !state) {
    expect(false, "external-actions fixture creates");
    if (state) lua_close(state);
    return;
  }
  luaL_openlibs(state);
  auto calls = std::make_shared<FakeHttpState>();
  FakeHttpTransport transport(calls);
  LuaSkinLegacyInputHost input;
  int navigations = 0;
  {
    auto modules = LuaSkinHostModules::create(state,
        {.fileSystem = fileSystem.get(), .httpTransport = &transport,
         .legacyInputHost = &input,
         .openBrowser = [&](std::string_view url) {
           ++navigations;
           return url == "https://example.com/skin";
         }});
    expect(modules.modules != nullptr, "external-actions host installs");
    if (modules.modules) {
      expect(!modules.modules->enableStateAccessors(), "external-actions exports install");
      const auto run = [&](const char *source) {
        const int status = luaL_dostring(state, source);
        if (status != 0) {
          std::cerr << lua_tostring(state, -1) << '\n';
          lua_pop(state, 1);
        }
        expect(status == 0, "external-actions Lua contract");
      };
      run(R"lua(
local m = main_state
assert(not m.open_url('https://example.com/skin'))
for _, limit in ipairs({0, -1, 1.5, 8388609, math.huge, 0/0}) do
  local id, err = m.http_get_async('https://fixture/utf8', 1000, limit)
  assert(id == nil and type(err) == 'string')
end
for _, args in ipairs({{}, {false}, {{}} , {'https://fixture/utf8', {}}, {'https://fixture/utf8', 1000, {}}}) do
  local ok, id, err = pcall(m.http_get_async, unpack(args))
  assert(ok and id == nil and type(err) == 'string')
end
assert(m.http_poll(99).status == 'failed' and not m.http_cancel(99))
)lua");
      LuaSkinLegacyInputGeneration edge;
      edge.justPressedGdxKeys.set(66);
      edge.pressedMouseButtons.set(1);
      edge.pointerX = 27;
      edge.pointerY = 32;
      edge.deltaX = -4;
      edge.deltaY = 5;
      edge.justTouched = true;
      input.publish(edge);
      run(R"lua(
local g = luajava.bindClass('com.badlogic.gdx.Gdx').input
assert(g:isKeyJustPressed(66) and not g:isKeyJustPressed(-1))
assert(g:isButtonPressed(1) and not g:isButtonPressed(0))
assert(g:getX() == 27 and g:getY() == 32)
assert(g:getDeltaX() == -4 and g:getDeltaY() == 5 and g:justTouched())
for _, url in ipairs({'file:///tmp/a', 'https://user@example.com/a', 'https://', string.rep('x',2049)}) do
  assert(not main_state.open_url(url))
end
assert(main_state.open_url('https://example.com/skin'))
assert(not main_state.open_url('https://example.com/skin'))
)lua");
      expect(navigations == 1, "browser needs a current gesture, valid URL and cooldown");
      modules.modules->setFrameCallbackActive(true);
      run("request_id = assert(main_state.http_get_async('https://fixture/utf8',1000,64))");
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      bool pending = true;
      while (pending && std::chrono::steady_clock::now() < deadline) {
        run("response = main_state.http_poll(request_id); return response.status");
        const char *status = lua_tostring(state, -1);
        pending = status && std::string_view(status) == "pending";
        lua_pop(state, 1);
        if (pending) std::this_thread::yield();
      }
      run(R"lua(
assert(response.status == 'completed' and response.status_code == 204 and response.error == '')
assert(#response.lines == 3 and response.lines[1] == 'alpha' and response.lines[3] == 'omega')
assert(main_state.http_poll(request_id).status == 'failed')
assert(not main_state.http_cancel(request_id))
)lua");
      expect(modules.modules->setExternalActionsEnabled(false), "external actions can be temporarily disabled");
      run(R"lua(
assert(not main_state.open_url('https://example.com/skin'))
assert(select(1, main_state.http_get_async('https://fixture/utf8')) == nil)
local disabled = main_state.http_poll(request_id)
assert(disabled.status == 'failed' and disabled.error == 'HTTP disabled')
assert(not main_state.http_cancel(request_id))
assert(main_state.file_write('temporary-delete.txt','keep'))
assert(not main_state.file_delete('temporary-delete.txt'))
assert(main_state.file_exists('temporary-delete.txt'))
)lua");
      expect(!modules.modules->setExternalActionsEnabled(true), "external actions restore prior capability");
      run("assert(main_state.file_delete('temporary-delete.txt'))");
    }
  }
  lua_close(state);
}

void testMainStateArgumentsUsePinnedLuaJConversions() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin");
  lua_State *state = luaL_newstate();
  if (!fileSystem || !state) {
    expect(false, "argument fixture creates filesystem and Lua state");
    if (state) lua_close(state);
    return;
  }
  luaL_openlibs(state);
  {
    LuaSkinLegacyInputHost input({.drawableWidth = 1920, .drawableHeight = 1080,
                                  .pressedKeys = {0, 4, 29}});
    auto modules = LuaSkinHostModules::create(
        state, {.fileSystem = fileSystem.get(), .legacyInputHost = &input});
    expect(modules.modules != nullptr, "argument fixture installs host modules");
    if (modules.modules) {
      SelectedMainState frame;
      modules.modules->setFrameState(&frame);
      expect(!modules.modules->enableStateAccessors(), "argument fixture enables state");
      const auto run = [&](const char *source, std::string_view message) {
        const int status = luaL_dostring(state, source);
        if (status != 0) {
          std::cerr << lua_tostring(state, -1) << '\n';
          lua_pop(state, 1);
        }
        expect(status == 0, message);
      };
      run("m = require('main_state'); assert(m.option(4294967466))",
          "option wraps its LuaJ integer ID");
      run(R"lua(
assert(m.option('autoplay_on'))
assert(m.number('score_rate') == 1023)
assert(m.float_number('score_rate') == 91.25)
assert(m.float_number(1102) == 91.25)
assert(m.text('title') == 'title')
)lua", "updated main-state selectors use named factories and the full float property domain");
      run(R"lua(
for _, value in ipairs({2147483647, 'unknown', 'time', 'lua_gauge', '\t90', false, {}}) do
  assert(m.option(value) == false)
  assert(m.number(value) == 0)
  assert(m.float_number(value) == 0)
  assert(m.text(value) == '')
end
assert(m.number(nil) == 0 and m.text() == '')
)lua", "updated main-state null factories return typed defaults without exposing internal bridge names");
      run(R"lua(
assert(select('#', m.numbers()) == 0)
local a,b,c,d,e = m.numbers(90, 'score_rate', nil, 71, {})
assert(a == 900 and b == 1023 and c == 0 and d == 456 and e == 0)
assert(select('#', m.numbers(nil, nil)) == 2)
assert(m.screen_width() == 1920 and m.screen_height() == 1080)
)lua", "updated variadic number and screen helpers preserve result shape and input snapshot dimensions");
      run(R"lua(
assert(m.timer_is_off(10000) and not m.timer_is_on(10000))
assert(m.timer_elapsed(10000) == -1 and m.timer_elapsed_ms(10000) == -1)
assert(m.timer_elapsed_seconds(10000) == -1)
assert(m.timer_is_on('4294977298') and not m.timer_is_off(10002))
assert(m.timer_elapsed(10002) == 69135 and m.timer_elapsed_ms(10002) == 69)
assert(math.abs(m.timer_elapsed_seconds(10002) - 0.069135) < 1e-12)
)lua", "updated timer helpers resolve IDs, preserve off sentinels, and convert elapsed units");
      frame.nowMicros = 53000;
      run("assert(m.timer_elapsed(10002) == -1321 and m.timer_elapsed_ms(10002) == -1)",
          "updated elapsed milliseconds truncate future timer deltas toward zero");
      frame.nowMicros = 123456;
      run("assert(m.number('4294967386') == 900)",
          "number wraps its numeric-string ID");
      run("assert(m.float_number(4294967313) == 0.5)",
          "float_number wraps its rate-property ID");
      run("assert(m.text(4294967306) == 'title')",
          "text wraps its string-property ID");
      run("local o = m.offset(4294967299); assert(o.x == 12 and o.a == 34)",
          "offset wraps its ID and returns the selected offset");
      run("assert(m.timer(4294977298) == 54321)",
          "timer wraps its ID");
      run("assert(m.event_index(4294967386) == 90)",
          "event_index wraps its ID and retains the image-index domain");
      run("assert(m.judge(4294967298) == 7)",
          "judge wraps its index");
      std::vector<std::vector<int>> executed;
      modules.modules->setEventExecutor({
          .context = &executed,
          .execute = [](void *context, int id, std::span<const int> arguments) noexcept {
            auto &calls = *static_cast<std::vector<std::vector<int>> *>(context);
            calls.push_back({id});
            calls.back().insert(calls.back().end(), arguments.begin(), arguments.end());
            return LuaSkinEventExecutionResult{};
          }});
      run(R"lua(
assert(m.event_exec(4294967338, 4294967303, -3.9))
assert(m.event_exec('42', nil, false))
assert(m.event_exec('malformed', '\t7', '7\n'))
assert(m.event_exec('0x2a', '0x-10', '1e999'))
assert(m.event_exec(0/0, {}, function() end))
assert(m.event_exec(true))
)lua", "event arguments accept LuaJ coercion at the dispatch boundary");
      expect(executed == std::vector<std::vector<int>>{
                 {42, 7, -3}, {42, 0, 0}, {0, 0, 0}, {42, -16, -1},
                 {0, 0, 0}, {0}},
             "executor receives literal expected LuaJ event IDs and arguments");
      run(R"lua(
for _, key in ipairs({29, 4294967325, '29', ' 29 ', '2.9e1', '0x1d', '4294967325', 'A'}) do
  assert(m.key_pressed(key), tostring(key))
end
for _, key in ipairs({'\t29', '29\n', 'unknown', '', '+', 'NaN', false}) do
  assert(not m.key_pressed(key), tostring(key))
end
assert(not m.key_pressed(nil))
assert(m.key_pressed('-') and m.key_pressed('0x-'))
)lua", "key_pressed distinguishes LuaJ numeric strings from key names");
      run(R"lua(
for _, pair in ipairs({{'0x[', 4}, {'0x\\', 5}, {'0x]', 6}, {'0x^', 7}, {'0x_', 8}, {'0x`', 9}}) do
  assert(m.set_volume_sys(pair[1]) and m.volume_sys() == pair[2], pair[1])
end
assert(m.key_pressed('0x['))
assert(not m.key_pressed('['))
)lua", "LuaJ hex scanning retains its punctuation digit aliases");
      run(R"lua(
assert(m.set_volume_bg('\t0.5') and m.volume_bg() == 0)
assert(m.set_volume_key('0.5\n') and m.volume_key() == 0)
assert(m.set_volume_sys('0x-1') and m.volume_sys() == -1)
assert(m.set_volume_bg(' 0.125 ') and m.volume_bg() == 0.125)
assert(m.set_volume_key(false) and m.volume_key() == 0)
)lua", "volume setters use LuaJ string conversion before float narrowing");
    }
  }
  lua_close(state);
}

void testAudioAndHttpArgumentsUsePinnedLuaJConversions() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin");
  lua_State *state = luaL_newstate();
  if (!fileSystem || !state) {
    expect(false, "audio/HTTP argument fixture creates filesystem and Lua state");
    if (state) lua_close(state);
    return;
  }
  luaL_openlibs(state);
  {
    auto audioCalls = std::make_shared<FakeAudioState>();
    LuaSkinAudioHost audio(*fileSystem, std::make_shared<FakeAudioBackend>(audioCalls));
    auto httpCalls = std::make_shared<FakeHttpState>();
    FakeHttpTransport http(httpCalls);
    auto modules = LuaSkinHostModules::create(
        state, {.fileSystem = fileSystem.get(), .httpTransport = &http,
                .audioHost = &audio});
    expect(modules.modules != nullptr, "audio/HTTP argument fixture installs modules");
    if (modules.modules) {
      expect(!modules.modules->enableStateAccessors(), "audio/HTTP fixture enables state");
      const auto run = [&](const char *source, std::string_view message) {
        const int status = luaL_dostring(state, source);
        if (status != 0) {
          std::cerr << lua_tostring(state, -1) << '\n';
          lua_pop(state, 1);
        }
        expect(status == 0, message);
      };
      run(R"lua(
local m = require('main_state')
assert(m.audio_play('coerce.ogg', '\t0.5'))
assert(m.audio_loop('coerce.ogg', '0.5\n'))
assert(m.audio_play('coerce.ogg', '0x['))
assert(m.audio_loop('coerce.ogg', ' 0.5 '))
assert(m.audio_play('coerce.ogg'))
assert(m.audio_loop('coerce.ogg', false))
)lua", "audio volume calls accept the pinned argument surface");
      expect(audioCalls->plays == std::vector<FakeAudioPlayCall>{
                 {{1}, 0.0F, false}, {{1}, 0.0F, true}, {{1}, 0.5F, false},
                 {{1}, 0.125F, true}, {{1}, 0.25F, false}, {{1}, 0.0F, true}},
             "audio volume uses LuaJ conversion, then clamps and scales by system volume");
      SelectedMainState frame;
      modules.modules->setFrameState(&frame);
      run(R"lua(
local m = require('main_state')
assert(m.set_volume_sys(0.75))
assert(m.audio_play('coerce.ogg', 0.5))
assert(m.audio_loop('coerce.ogg', 1))
)lua", "audio calls can follow a volume setter in the same callback");
      expect(audioCalls->plays.size() == 8 &&
                 audioCalls->plays[6].volume == 0.375F &&
                 audioCalls->plays[7].volume == 0.75F,
             "audio playback reads current frame volume before the backend settings commit");
      run(R"lua(
local m = require('main_state')
for _, value in ipairs({4294968796, '4294968796', '0x[', 0/0, math.huge}) do
  assert(select(2, m.http_get('https://fixture/arguments', value)))
end
assert(select(2, m.http_get('https://fixture/arguments', nil)))
for _, value in ipairs({'\t1500', '1500\n', 'malformed', false, {}}) do
  assert(not pcall(m.http_get, 'https://fixture/invalid-argument', value))
end
)lua", "HTTP optint accepts LuaJ numeric values and rejects nonnumeric arguments");
      std::vector<int> timeouts;
      for (const auto &call : httpCalls->calls) timeouts.push_back(call.timeoutMilliseconds);
      expect(timeouts == std::vector<int>{1500, 1500, 4, 1, 1, 1000},
             "HTTP wraps optint before clamping and invalid arguments never reach transport");
      httpCalls->calls.clear();
      run(R"lua(
for _, value in ipairs({4294968796, '4294968796', '0x[', 0/0, math.huge}) do
  local connection = luajava.newInstance('java.net.URL', 'https://fixture/legacy-arguments'):openConnection()
  connection:setConnectTimeout(value)
  connection:connect()
end
for _, value in ipairs({'\t1500', '1500\n', 'malformed', false, {}}) do
  local connection = luajava.newInstance('java.net.URL', 'https://fixture/legacy-invalid'):openConnection()
  assert(not pcall(connection.setConnectTimeout, connection, value))
end
)lua", "legacy timeout checkint uses LuaJ numeric parsing and rejects nonnumeric values");
      timeouts.clear();
      for (const auto &call : httpCalls->calls) timeouts.push_back(call.timeoutMilliseconds);
      expect(timeouts == std::vector<int>{1500, 1500, 4, 1, 1},
             "legacy HTTP wraps checkint before clamping and invalid arguments never reach transport");
    }
  }
  lua_close(state);
}

void testTimerAndEventUtilityClosures() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin");
  lua_State *state = luaL_newstate();
  if (!fileSystem || !state) {
    expect(false, "utility fixture creates filesystem and Lua state");
    if (state) lua_close(state);
    return;
  }
  luaL_openlibs(state);
  {
    auto modules = LuaSkinHostModules::create(state, {.fileSystem = fileSystem.get()});
    expect(modules.modules != nullptr, "utility fixture installs host modules");
    if (modules.modules) {
      SelectedMainState frame;
      modules.modules->setFrameState(&frame);
      expect(!modules.modules->enableStateAccessors(), "utility fixture enables state");
      const auto run = [&](const char *source, std::string_view message) {
        const int status = luaL_dostring(state, source);
        if (status != 0) {
          std::cerr << lua_tostring(state, -1) << '\n';
          lua_pop(state, 1);
        }
        expect(status == 0, message);
        return status == 0;
      };
      std::vector<int> executed;
      modules.modules->setEventExecutor({
          .context = &executed,
          .execute = [](void *context, int id, std::span<const int> arguments) noexcept {
            auto &values = *static_cast<std::vector<int> *>(context);
            values.assign({id});
            values.insert(values.end(), arguments.begin(), arguments.end());
            return LuaSkinEventExecutionResult{};
          }});
      run(R"lua(
local event = require("event_util")
local main = require("main_state")
local observed = event.event_observe_turn_true(function() return true end,
  function(...) assert(select('#', ...) == 0); main.event_exec(42, 7, -3) end)
assert(observed(99, 88) == true)
)lua", "utility actions discard wrapper arguments and retain explicit event arguments");
      expect(executed == std::vector<int>({42, 7, -3}),
             "utility action forwards explicit arguments to the event executor");
      run("assert(require('timer_util').timer_function(4294977298)() == 54321)",
          "timer IDs use LuaJ long-to-int wrapping");
      run(R"lua(
local timer = require("timer_util")
assert(not timer.is_timer_off("-inf"))
for _, value in ipairs({"-inf", "inf", "Infinity", "NaN", "\t1", "1\n", "-0x10", "+0x10", "0x1.8"}) do
  assert(timer.now_timer(value) == 123456, value)
end
assert(timer.now_timer("  +1.9  ") == 123455)
assert(timer.now_timer("0x10") == 123440)
assert(timer.now_timer("0x-10") == 123472)
assert(timer.now_timer("-2e1") == 123476)
assert(timer.is_timer_off("-9223372036854775808"))
assert(timer.now_timer("1." .. string.rep("0", 62) .. "ignored") == 123455)
)lua", "timer utility strings follow LuaJ space, hex, special-value and truncation rules");
      const bool ready = run(R"lua(
t = require("timer_util")
e = require("event_util")
m = require("main_state")
off = m.timer_off_value
assert(t.now_timer(off) == 0)
assert(t.now_timer(120000) == 3456)
assert(t.now_timer(124000) == -544)
assert(t.is_timer_on(0) and not t.is_timer_off(0))
assert(t.is_timer_off(off) and not t.is_timer_on(off))
observe = t.timer_function(10001)
assert(observe() == off)
m.set_timer(10001, 98765)
assert(observe() == 98765)
condition = false
booleanTimer = t.timer_observe_boolean(function() return condition end)
otherTimer = t.timer_observe_boolean(function() return condition end)
assert(booleanTimer() == off)
condition = true
assert(booleanTimer() == 123456)
p = t.new_passive_timer()
q = t.new_passive_timer()
assert(p.timer() == off and q.timer() == off)
assert(p.turn_on() == true and p.timer() == 123456)
)lua", "timer utilities expose microsecond values and independent initial states");
      if (ready) {
        frame.nowMicros = 200000;
        run(R"lua(
assert(booleanTimer() == 123456 and otherTimer() == 200000)
condition = false
assert(booleanTimer() == off)
assert(p.turn_on() == true and p.timer() == 123456)
assert(q.turn_on() == true and q.timer() == 200000)
assert(p.turn_on_reset() == true and p.timer() == 200000)
assert(p.turn_off() == true and p.timer() == off and q.timer() == 200000)
assert(p.turn_off() == true)
)lua", "timer closures retain, reset, turn off, and isolate their state");
        frame.nowMicros = 210000;
        run(R"lua(
condition = true
assert(booleanTimer() == 210000)
local risingCount, timerCount, onCount, offCount = 0, 0, 0, 0
local condition, value = false, off
local function noArgs(...) assert(select('#', ...) == 0) end
local rising = e.event_observe_turn_true(function() return condition end,
  function(...) noArgs(...); risingCount = risingCount + 1; return false end)
local changed = e.event_observe_timer(function() return value end,
  function(...) noArgs(...); timerCount = timerCount + 1 end)
local turnedOn = e.event_observe_timer_on(function() return value end,
  function(...) noArgs(...); onCount = onCount + 1 end)
local turnedOff = e.event_observe_timer_off(function() return value end,
  function(...) noArgs(...); offCount = offCount + 1 end)
local function poll()
  assert(rising(12, 34) == true and changed(12, 34) == true)
  assert(turnedOn(12, 34) == true and turnedOff(12, 34) == true)
end
poll(); poll()
assert(risingCount == 0 and timerCount == 0 and onCount == 0 and offCount == 1)
condition, value = true, 1000
poll(); poll()
assert(risingCount == 1 and timerCount == 1 and onCount == 1 and offCount == 1)
value = 2000
poll()
assert(timerCount == 2 and onCount == 1)
condition, value = false, off
poll()
assert(timerCount == 2 and offCount == 2)
condition, value = true, 2000
poll()
assert(risingCount == 2 and timerCount == 2 and onCount == 2)
value = 3000
poll()
assert(timerCount == 3)
local second = e.event_observe_timer(function() return value end,
  function() timerCount = timerCount + 10 end)
assert(second() == true and timerCount == 13)
intervalCount = 0
limited = e.event_min_interval(10, function(...)
  noArgs(...); intervalCount = intervalCount + 1; return false
end)
assert(limited(12, 34) == true and intervalCount == 1)
assert(limited() == true and intervalCount == 1)
local other = e.event_min_interval(10, function() intervalCount = intervalCount + 10 end)
assert(other() == true and intervalCount == 11)
local zeroCount = 0
local zero = e.event_min_interval(0, function() zeroCount = zeroCount + 1 end)
zero(); zero()
assert(zeroCount == 2)
local wrappedCount = 0
local wrapped = e.event_min_interval(4294967296, function() wrappedCount = wrappedCount + 1 end)
wrapped(); wrapped()
assert(wrappedCount == 2)
)lua", "event observers follow upstream edges, discard arguments, and isolate state");
        frame.nowMicros = 219999;
        run("assert(limited() == true and intervalCount == 11)",
            "minimum interval suppresses an event one microsecond before boundary");
        frame.nowMicros = 220000;
        run("assert(limited() == true and intervalCount == 12)",
            "minimum interval executes at the exact millisecond boundary");
        frame.nowMicros = 229999;
        run("assert(limited() == true and intervalCount == 12)",
            "suppressed calls do not reset the last execution time");
        frame.nowMicros = 230000;
        run("assert(limited() == true and intervalCount == 13)",
            "minimum interval repeats from its last successful execution");
      }
    }
  }
  lua_close(state);
}

// Opt-in timing of the real Lua -> virtual filesystem -> UTF-8 -> line path.
// Fixture construction and Lua chunk compilation are outside the measurement.
void benchmarkFileHelpers() {
  auto fileSystem = fixture().createFileSystem("shape.luaskin", true);
  if (!fileSystem) { expect(false, "file benchmark creates a filesystem"); return; }
  lua_State *state = luaL_newstate();
  if (!state) { expect(false, "file benchmark creates a Lua state"); return; }
  luaL_openlibs(state);
  {
    auto modules = LuaSkinHostModules::create(state, {.fileSystem = fileSystem.get()});
    if (!modules.modules || modules.modules->installConfiguration({}) ||
        modules.modules->enableStateAccessors()) {
      expect(false, "file benchmark installs the configured host");
    } else {
      int status = luaL_dostring(state, R"lua(
local state = require("main_state")
local line = "제목: 青空の向こう側 - piano mix 😀\n"
assert(state.file_write("benchmark.txt", string.rep(line, 1400)))
function benchmark_count(iterations)
  local total = 0
  for i = 1, iterations do total = total + state.file_count_lines("benchmark.txt") end
  assert(total == 1400 * iterations)
end
function benchmark_read(iterations)
  local total = 0
  for i = 1, iterations do
    local lines = state.file_read_lines("benchmark.txt")
    assert(lines[1] == line:sub(1, -2))
    total = total + #lines
  end
  assert(total == 1400 * iterations)
end
)lua");
      expect(status == 0, "file benchmark writes its multilingual corpus");
      if (status == 0) {
        for (const char *name : {"benchmark_count", "benchmark_read"}) {
          for (const int iterations : {20, 400}) {
            lua_getglobal(state, name);
            lua_pushinteger(state, iterations);
            const auto start = std::chrono::steady_clock::now();
            status = lua_pcall(state, 1, 0, 0);
            const double micros = std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - start).count() / iterations;
            expect(status == 0, "file benchmark preserves every line");
            if (status != 0) { lua_pop(state, 1); break; }
            if (iterations == 400) std::cout << name << " us/file=" << micros << '\n';
          }
        }
      } else {
        std::cerr << lua_tostring(state, -1) << '\n';
        lua_pop(state, 1);
      }
    }
  }
  lua_close(state);
}

void testIndexedNumericCatalogMatchesExactAdmission() {
  const auto catalog = gameplaySkinBuiltinCatalog();
  const SkinBindingType types[] = {
      {.kind = SkinBindingKind::BooleanProperty},
      {.kind = SkinBindingKind::IntegerProperty},
      {.kind = SkinBindingKind::IntegerProperty,
       .integerDomain = SkinIntegerPropertyDomain::ImageIndex},
      {.kind = SkinBindingKind::FloatProperty},
      {.kind = SkinBindingKind::FloatProperty,
       .floatDomain = SkinFloatPropertyDomain::FloatValue},
      {.kind = SkinBindingKind::StringProperty},
      {.kind = SkinBindingKind::TimerProperty},
      {.kind = SkinBindingKind::FloatWriter},
      {.kind = SkinBindingKind::StringWriter},
      {.kind = SkinBindingKind::Event},
  };
  for (const auto type : types) {
    for (int selector = -4100; selector <= 4100; ++selector) {
      if (gameplaySkinBuiltinNumericContains(type, selector) !=
          catalog.contains(type, SkinBuiltinPropertySelector{selector})) {
        expect(false, "indexed catalog preserves numeric selectors and typed domains");
        return;
      }
    }
    for (int selector : {std::numeric_limits<int>::min(), -65536, -4097,
                         -4096, 4095, 4096, 65535, 65536,
                         std::numeric_limits<int>::max()}) {
      expect(gameplaySkinBuiltinNumericContains(type, selector) ==
                 catalog.contains(type, SkinBuiltinPropertySelector{selector}),
             "indexed catalog preserves timer/event ranges and integer boundaries");
    }
  }
  for (const auto type : {
           SkinBindingType{.kind = static_cast<SkinBindingKind>(255)},
           SkinBindingType{.kind = SkinBindingKind::IntegerProperty,
                           .integerDomain = static_cast<SkinIntegerPropertyDomain>(255)},
           SkinBindingType{.kind = SkinBindingKind::FloatProperty,
                           .floatDomain = static_cast<SkinFloatPropertyDomain>(255)},
           SkinBindingType{.kind = SkinBindingKind::BooleanProperty,
                           .integerDomain = SkinIntegerPropertyDomain::ImageIndex,
                           .floatDomain = SkinFloatPropertyDomain::FloatValue}}) {
    for (const int selector : {-3035, -1, 0, 1, 30, 1000, 4096}) {
      expect(gameplaySkinBuiltinNumericContains(type, selector) ==
                 catalog.contains(type, SkinBuiltinPropertySelector{selector}),
             "numeric admission preserves invalid domains and ignores irrelevant domains");
    }
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--file-contract-only") {
    LuaRuntimeTestHooks::setWallTime(std::chrono::steady_clock::time_point{});
    testUpdatedFileFacadeAndDeletion();
    testPinnedMainStateFileSurfaceAndClosedLegacyFileFacade();
    return failures == 0 ? 0 : 1;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--benchmark-files") {
    benchmarkFileHelpers();
    return failures == 0 ? 0 : 1;
  }
  // Host semantics are independent of scheduler time; deadline enforcement
  // is covered by lua_skin_runtime_tests with controlled and real clocks.
  LuaRuntimeTestHooks::setWallTime(std::chrono::steady_clock::time_point{});
  testIndexedNumericCatalogMatchesExactAdmission();
  testAudioAndHttpArgumentsUsePinnedLuaJConversions();
  testHttpLuaAllocationFailureCanRecover();
  testRuntimeExternalActionsAndAsyncHttpSurface();
  testMainStateArgumentsUsePinnedLuaJConversions();
  testTimerAndEventUtilityClosures();
  testExactShapeAndEnabledOptionsPreserveAuthoredDuplicates();
  testGetPathUsesBeatorajaEntryParentPaths();
  testGetPathUsesBeatorajaSourceSemantics();
  testCapturedGetPathRemainsAvailableAtRenderTransition();
  testGetPathCanLoadAnEntryParentSibling();
  testUnknownDirectMainStateLookupsReturnDefaults();
  testSelectedMainStateSurfaceUsesBoundConfiguredState();
  testUpdatedFileFacadeAndDeletion();
  testPinnedMainStateFileSurfaceAndClosedLegacyFileFacade();
  testPinnedBoundedHttpAndClosedLegacyReaderFacade();
  testPinnedAudioSurfaceOwnsResolvedBackendIdentities();
  testAudioHostBoundsIdentitiesAndHonorsSessionCancellation();
  testAudioHostSuspendsAndRestoresActivePlayback();
  testPinnedLegacyInputSurfaceUsesImmutableSnapshots();
  testLegacyInputGenerationPublicationIsBoundedAndNeverStale();
  testIoLinesUsesTheVirtualSkinFileSystem();
  testIoReadClampsHugeRequestedCountToAvailableBytes();
  testIoOpenReadsUtf8NamedSkinFiles();
  testLuaHostCapsModulePathExpansionBeforeAllocatingCandidate();
  testLuaHostBoundsModuleSearchTemplateIterations();
  testLuaHostCapsLineReadsBeforeGrowingHostStrings();
  testLuaSeekArithmeticClampsOrRejectsWithoutOverflow();
  testLuaHostPhysicalPathsPreserveUtf8Bytes();
  return gameplay_skin_ledger_evidence::finish(
      argc, argv, "lua_skin_host_modules_tests", failures,
      "assertion(s) failed", "lua skin host modules tests passed");
}
