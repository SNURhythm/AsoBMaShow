#pragma once

#include <array>
#include <optional>
#include <string_view>
#include <utility>

namespace skin {

// FloatPropertyFactory names are independent of integer and string selectors.
// The same table drives catalog admission and resolution in all three scenes.
struct BeatorajaRateProperty {
  std::string_view name;
  int id;
  bool writable = false;
};

inline constexpr auto kBeatorajaRateProperties = std::to_array<BeatorajaRateProperty>({
    {"musicselect_position", 1, true},
    {"lanecover", 4},
    {"lanecover2", 5},
    {"music_progress", 6},
    {"skinselect_position", 7, true},
    {"ranking_position", 8, true},
    {"mastervolume", 17, true},
    {"keyvolume", 18, true},
    {"bgmvolume", 19, true},
    {"practice_position", 20, true},
    {"music_progress_bar", 101},
    {"load_progress", 102},
    {"level", 103},
    {"level_beginner", 105},
    {"level_normal", 106},
    {"level_hyper", 107},
    {"level_another", 108},
    {"level_insane", 109},
    {"scorerate", 110},
    {"scorerate_final", 111},
    {"bestscorerate_now", 112},
    {"bestscorerate", 113},
    {"targetscorerate_now", 114},
    {"targetscorerate", 115},
    {"rate_pgreat", 140},
    {"rate_great", 141},
    {"rate_good", 142},
    {"rate_bad", 143},
    {"rate_poor", 144},
    {"rate_maxcombo", 145},
    {"rate_exscore", 147},
});

// Preserve the upstream spelling of "timign_stddev".
inline constexpr auto kBeatorajaFloatValueProperties =
    std::to_array<std::pair<std::string_view, int>>({
        {"score_rate", 1102},
        {"total_rate", 1115},
        {"score_rate2", 155},
        {"duration_average", 372},
        {"timing_average", 374},
        {"timign_stddev", 376},
        {"perfect_rate", 85},
        {"great_rate", 86},
        {"good_rate", 87},
        {"bad_rate", 88},
        {"poor_rate", 89},
        {"rival_perfect_rate", 285},
        {"rival_great_rate", 286},
        {"rival_good_rate", 287},
        {"rival_bad_rate", 288},
        {"rival_poor_rate", 289},
        {"best_rate", 183},
        {"rival_rate", 122},
        {"target_rate", 135},
        {"target_rate2", 157},
        {"hispeed", 310},
        {"groovegauge_1p", 1107},
        {"chart_averagedensity", 367},
        {"chart_enddensity", 362},
        {"chart_peakdensity", 360},
        {"chart_totalgauge", 368},
        {"loading_progress", 165},
        {"ir_totalclearrate", 227},
        {"ir_totalfullcomborate", 229},
        {"ir_player_noplay_rate", 203},
        {"ir_player_failed_rate", 211},
        {"ir_player_assist_rate", 205},
        {"ir_player_lightassist_rate", 207},
        {"ir_player_easy_rate", 213},
        {"ir_player_normal_rate", 215},
        {"ir_player_hard_rate", 217},
        {"ir_player_exhard_rate", 209},
        {"ir_player_fullcombo_rate", 219},
        {"ir_player_perfect_rate", 223},
        {"ir_player_max_rate", 225},
    });

[[nodiscard]] inline std::optional<int>
beatorajaFloatPropertySelector(std::string_view name) noexcept {
  for (const auto &property : kBeatorajaRateProperties) {
    if (name == property.name) return property.id;
  }
  for (const auto &[candidate, id] : kBeatorajaFloatValueProperties) {
    if (name == candidate) return id;
  }
  return std::nullopt;
}

} // namespace skin
