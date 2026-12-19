#pragma once

#include "Skin2DRenderer.h"

#include "../../scene/ResultScene.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace skin {

struct ResultSkinAudioState {
  std::array<std::optional<float>, 3> volumes{};
  std::function<bool(int, float)> write;
  SkinSafetyPolicy safetyPolicy{};
};

// Decide and Result share song, configuration and artwork properties. Neither
// projects a live playfield. Decide has its own timers and no result score.
class ResultSkinStateBridge final : public ISkinFrameState {
public:
  ResultSkinStateBridge(ResultSkinData data, std::uint64_t frameSerial,
                        std::int64_t elapsedMillis,
                        const BeatorajaSkinConfiguration *configuration = nullptr,
                        const BeatorajaSkinModel *model = nullptr,
                        std::unordered_map<int, std::int64_t> *persistentCustomTimers = nullptr,
                        ResultSkinAudioState audioState = {});

  std::uint64_t frameSerial() const noexcept override;
  SkinPropertyLookup<bool>
  booleanProperty(const SkinBuiltinPropertySelector &) override;
  SkinPropertyLookup<std::int64_t>
  integerProperty(const SkinBuiltinPropertySelector &,
                  SkinIntegerPropertyDomain) override;
  SkinPropertyLookup<double>
  floatProperty(const SkinBuiltinPropertySelector &,
                SkinFloatPropertyDomain) override;
  SkinPropertyLookup<std::string_view>
  stringProperty(const SkinBuiltinPropertySelector &) override;
  SkinPropertyLookup<SkinRuntimeOffset> offsetProperty(int) override;
  std::int64_t timerProperty(const SkinBuiltinPropertySelector &) override;
  bool setTimerProperty(int, std::int64_t) override;
  bool setFloatProperty(int, double) override;
  std::span<const SkinProjectedNoteView> projectedNotes() const noexcept override;
  std::span<const SkinProjectedLongNoteView>
  projectedLongNotes() const noexcept override;
  std::span<const SkinProjectedLineView> projectedLines() const noexcept override;
  SkinGameplayGraphStateView gameplayGraphState() const noexcept override;
  SkinGaugeStateView gaugeState() const noexcept override;
  SkinJudgeStateView judgeState(int player) const noexcept override;
  SkinNoteExpansionStateView noteExpansionState() const noexcept override;
  void setCustomTimer(int, std::int64_t);
  // Only used while configuring Decide. Render frames use prepared flags.
  void setArtworkProbe(std::function<bool(int)> probe) {
    artworkProbe_ = std::move(probe);
  }

private:
  [[nodiscard]] std::optional<int> integerSelector(
      const SkinBuiltinPropertySelector &) const noexcept;
  [[nodiscard]] std::optional<int> count(Judgement) const noexcept;
  [[nodiscard]] std::optional<int> score() const noexcept;
  [[nodiscard]] std::optional<int> maxScore() const noexcept;
  [[nodiscard]] std::optional<int> maxCombo() const noexcept;
  [[nodiscard]] std::optional<float> finalGauge() const noexcept;
  [[nodiscard]] std::optional<int> currentClearRank() const;
  [[nodiscard]] std::optional<int> currentClearImageIndex() const;
  [[nodiscard]] std::optional<int>
  timing(Judgement judgement, bool early) const noexcept;

  [[nodiscard]] std::optional<float> audioVolume(int) const noexcept;

  ResultSkinData data_;
  ResultSkinAudioState audioState_;
  std::function<bool(int)> artworkProbe_;
  std::uint64_t frameSerial_ = 0;
  std::int64_t elapsedMillis_ = 0;
  std::string stringValue_;
  std::vector<float> gaugeHistory_;
  std::uint64_t gaugeRevision_ = 0;
  const BeatorajaSkinConfiguration *configuration_ = nullptr;
  const BeatorajaSkinModel *model_ = nullptr;
  std::unordered_map<int, std::int64_t> customTimerValues_;
  std::unordered_map<int, std::int64_t> *persistentCustomTimers_ = nullptr;
};

} // namespace skin
