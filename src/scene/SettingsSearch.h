#pragma once

#include "../text/UnicodeWhitespace.h"

#include <utf8proc.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace settings_search {
enum class Destination { Profile, Calibration, Scroll, Input, Background, General, Audio, Display, Tables, Library, Ir, Legal, Skin, BuiltInLane, Notes, Effects, Hud, Overlays, Manage };
struct Result { Destination destination; std::string_view title; std::string_view aliases; };
// The first entry for each destination names the section shown in search results.
inline constexpr auto entries = std::to_array<Result>({
  {Destination::Skin, "settings.clarity.skin_edit", "skin options fast slow fast/slow timing +/- ms +-ms ±ms judge detail wmix lr2 beatoraja framing viewport"},
  {Destination::Overlays, "settings.clarity.overlays", "shared hud judgement indicator counter histogram colors colour"},
  {Destination::Hud, "settings.clarity.builtin_hud", "built-in builtin judgement combo gauge pacemaker timing text size bold position"},
  {Destination::BuiltInLane, "settings.clarity.builtin_lane", "built-in builtin lane width length angle opacity scratch judge line measure line"},
  {Destination::Notes, "settings.notes.title", "built-in builtin notes color colour thickness mine long note"},
  {Destination::Effects, "settings.skins.effects.label", "built-in builtin keybomb beam particles color colour"},
  {Destination::Manage, "settings.clarity.manage", "install import skin zip package folder rescan revalidate revision diagnostics troubleshooting sound set toolbar safety"},
  {Destination::Calibration, "settings.navigation.timing.label", "calibration timing offset input audio visual delay bluetooth"},
  {Destination::Scroll, "settings.navigation.lane.label", "scroll visibility lane cover lift hidden green number hispeed speed invisible processed start indicators preview"},
  {Destination::Input, "settings.navigation.input.label", "keyboard controller gamepad touch flick tap bind key mapping scratch"},
  {Destination::Background, "settings.navigation.background.label", "background bga brightness blur video"},
  {Destination::Profile, "settings.navigation.profile.label", "player profile name switch export import"},
  {Destination::General, "settings.navigation.general.label", "language theme dark light"},
  {Destination::Audio, "settings.navigation.audio.label", "audio sound latency"},
  {Destination::Display, "settings.navigation.display.label", "display screen resolution fullscreen refresh monitor orientation"},
  {Destination::Tables, "settings.navigation.difficulty_tables.label", "difficulty tables update url"},
  {Destination::Library, "settings.navigation.bms_library.label", "bms library folder scan cache archive storage"},
  {Destination::Ir, "settings.clarity.ir", "internet ranking account login upload sync"},
  {Destination::Legal, "settings.legal.title", "licenses credits legal"},
  {Destination::Audio, "settings.audio.volume.master.label", "master volume"},
  {Destination::Audio, "settings.audio.volume.bgm.label", "bgm volume background music"},
  {Destination::Audio, "settings.audio.volume.keysound.label", "keysound volume"},
  {Destination::Audio, "settings.audio.volume.gameplay_sfx.label", "gameplay sfx volume sound effects"},
  {Destination::Audio, "settings.audio.volume.menu_sfx.label", "menu non-gameplay sfx volume sound effects"},
  {Destination::Audio, "settings.timing.input_audio.label", "keysound input trigger auto timed"},
  {Destination::Audio, "settings.audio.count_in.label", "count-in count in countin metronome"},
  {Destination::Audio, "settings.audio.mono.label", "mono audio"},
  {Destination::Audio, "settings.audio.output_device.label", "output device speakers headphones"},
  {Destination::Audio, "settings.audio.sample_rate.label", "sample rate hz"},
  {Destination::Audio, "settings.audio.buffer_size.label", "buffer size latency"},
  {Destination::Calibration, "settings.timing.audio_offset.label", "audio offset delay"},
  {Destination::Calibration, "settings.timing.visual_offset.label", "visual offset delay"},
  {Destination::Input, "settings.timing.note_priority.label", "note priority"},
  {Destination::Input, "settings.input.chattering.label", "chattering debounce double input threshold ms"},
  {Destination::Input, "settings.visual.touch_points.label", "touch points"},
  {Destination::Display, "settings.display.window_mode.label", "window mode fullscreen"},
  {Destination::Display, "settings.display.resolution.label", "resolution"},
  {Destination::Display, "settings.display.vertical_sync.label", "vsync vertical sync"},
  {Destination::Display, "settings.display.frame_cap.label", "frame cap fps"},
  {Destination::Display, "settings.display.anti_aliasing.label", "anti-aliasing antialiasing msaa"},
  {Destination::Background, "settings.visual.bga_playback.label", "bga playback"},
  {Destination::Background, "settings.visual.bga_aspect.label", "bga aspect ratio"},
  {Destination::Background, "settings.visual.bga_brightness.label", "bga brightness dim"},
  {Destination::Background, "settings.visual.bga_blur.label", "bga blur"},
  {Destination::General, "settings.language.title", "language"},
  {Destination::General, "settings.misc.theme.label", "theme light dark"},
  {Destination::Overlays, "settings.skins.judgement_indicator.label", "judgement timing histogram indicator"},
  {Destination::Overlays, "settings.skins.judgement_counter.label", "judgement totals counter"},
  {Destination::Overlays, "settings.skins.counter_position.label", "counter position top left right"},
  {Destination::Overlays, "settings.skins.indicator_y.percent_label", "indicator position height"},
  {Destination::Hud, "settings.skins.gauge_position.label", "gauge position"},
  {Destination::Hud, "settings.skins.judgement_feedback.label", "judgement combo timing text"},
  {Destination::BuiltInLane, "settings.skins.lane_length.label", "lane length"},
  {Destination::BuiltInLane, "settings.skins.lane_angle_deg.label", "lane angle"},
  {Destination::Effects, "settings.skins.beam_length.percent_label", "beam length"},
  {Destination::Effects, "settings.keybomb.title", "keybomb"},
  {Destination::Skin, "settings.clarity.timing", "custom timing fast slow milliseconds ±ms"},
  {Destination::Skin, "settings.clarity.framing", "custom framing viewport zoom"},
  {Destination::Skin, "settings.clarity.options", "custom skin options files offsets"},
  {Destination::Scroll, "settings.lane.covers.title", "lane cover lift hidden"},
  {Destination::Scroll, "settings.lane.visible_time.label", "visible time green number speed"},
  {Destination::Scroll, "settings.visual.invisible_notes.label", "invisible notes"},
  {Destination::Scroll, "settings.visual.mark_processed_notes.label", "processed notes"},
  {Destination::Scroll, "settings.visual.start_lane_indicators.label", "start lane indicators"},
});

inline constexpr std::string_view sectionTitle(Destination destination) {
  const auto section = std::ranges::find(entries, destination, &Result::destination);
  return section == entries.end() ? std::string_view{} : section->title;
}

inline std::string folded(std::string_view text) {
  if (text.empty()) return {};
  // Normalize comparison copies only. Composed Hangul and kana, width
  // variants and Unicode spaces should all find the same destinations.
  utf8proc_uint8_t *bytes = nullptr;
  const auto length = utf8proc_map(
      reinterpret_cast<const utf8proc_uint8_t *>(text.data()),
      static_cast<utf8proc_ssize_t>(text.size()), &bytes,
      static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_COMPAT |
                                     UTF8PROC_COMPOSE | UTF8PROC_CASEFOLD));
  const std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)> mapped(bytes, &std::free);
  if (length <= 0) return {};
  std::string_view remaining(reinterpret_cast<const char *>(mapped.get()),
                             static_cast<std::size_t>(length));
  std::string result;
  result.reserve(remaining.size());
  while (!remaining.empty()) {
    const auto space = asobmashow::text::whitespaceBytes(remaining);
    result += space ? ' ' : remaining.front();
    remaining.remove_prefix(space ? space : 1);
  }
  return result;
}

template<class Resolve>
std::vector<Result> search(std::string_view query, Resolve resolve) {
  const auto normalized = folded(query);
  std::vector<std::string> words;
  for (std::size_t start = normalized.find_first_not_of(" \t\r\n"); start != std::string::npos;) {
    const auto end = normalized.find_first_of(" \t\r\n", start);
    words.push_back(normalized.substr(start, end - start));
    start = end == std::string::npos ? end : normalized.find_first_not_of(" \t\r\n", end);
  }
  if (words.empty()) return {};
  std::vector<Result> results;
  for (const auto &entry : entries) {
    auto haystack = folded(resolve(entry.title)) + " " + folded(entry.aliases);
    const auto section = sectionTitle(entry.destination);
    if (section != entry.title) haystack += " " + folded(resolve(section));
    if (std::ranges::all_of(words, [&](const auto &word) { return haystack.find(word) != std::string::npos; }))
      results.push_back(entry);
  }
  return results;
}
} // namespace settings_search
