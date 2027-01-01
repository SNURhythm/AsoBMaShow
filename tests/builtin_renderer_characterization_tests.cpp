#include "scene/play/GameplaySimulation.h"
#include "scene/play/RealtimeGameplayAuthorityPolicy.h"
#include "scene/play/JudgementTimingSample.h"
#include "scene/play/GameplayCandidateSelection.h"
#include "GameplayKeyMode.h"
#include "input/RhythmInputHandler.h"
#include "rendering/RenderPlan.h"
#include "rendering/ShaderManager.h"
#include "rendering/UniformCache.h"
#include "rendering/common.h"
#include "scene/play/BMSRenderer.h"
#include "scene/SettingsPreviewChart.h"
#include "scene/OffsetCalibration.h"
#include "scene/SettingsSceneShared.h"
#include "scene/play/StartLaneIndicatorGeometry.h"
#include "settings/BuiltInNoteEditing.h"
#include "settings/BuiltInScratchGradient.h"
#include "settings/NumericInput.h"
#include "view/DropdownView.h"
#include "view/KeybombPreviewView.h"
#include "scene/play/KeybombEffect.h"
#include "scene/play/LaneBeamClip.h"
#include "scene/play/GameplayNoteSubmissionOrder.h"
#include "view/IconText.h"
#include "scene/SettingsPreviewAutoPlay.h"
#include "scene/SettingsPreviewPlayback.h"
#include "view/ColorPickerView.h"
#include "view/ColorPickerPopup.h"
#include "view/OverlayPortal.h"
#include "scene/play/BeatorajaHiSpeedChart.h"
#include "scene/SettingsScenePreviewAuthority.h"
#include "scene/play/GameplayGeometry.h"
#include "scene/play/PlayfieldChartVisualModel.h"
#include "scene/play/PlayfieldProjection.h"
#include "scene/play/PlayfieldVisualState.h"
#include "support/AllocationFailure.h"

#include <bgfx/bgfx.h>
#include <bx/math.h>
#include <lodepng.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#ifndef ASOBMASHOW_BMS_RENDERER_CHARACTERIZATION
#error "The built-in characterization target requires the recorder seam"
#endif

namespace rendering {
bgfx::VertexLayout PosTexCoord0Vertex::ms_decl;
bgfx::VertexLayout PosColorVertex::ms_decl;
bgfx::VertexLayout PosTexVertex::ms_decl;
int window_width = design_width;
int window_height = design_height;
int render_width = 1280;
int render_height = 720;
float widthScale = 1.0F;
float heightScale = 1.0F;
float ui_scale_x = 2.0F / 3.0F;
float ui_scale_y = 2.0F / 3.0F;
int ui_offset_x = 0;
int ui_offset_y = 0;
int ui_view_width = 1280;
int ui_view_height = 720;
Camera *main_camera = nullptr;
Camera game_camera{main_view};

void updateUIScale(int renderW, int renderH) {
  render_width = renderW;
  render_height = renderH;
  window_width = design_width;
  ui_scale_x = static_cast<float>(renderW) / static_cast<float>(window_width);
  ui_scale_y = ui_scale_x;
  window_height = static_cast<int>(renderH / ui_scale_y);
  ui_view_width = renderW;
  ui_view_height = renderH;
  ui_offset_x = 0;
  ui_offset_y = 0;
}
} // namespace rendering

namespace {

using Json = nlohmann::ordered_json;
namespace characterization = bms_renderer_characterization;

constexpr unsigned kDrawableWidth = 1280;
constexpr unsigned kDrawableHeight = 720;
constexpr long long kRenderMicros = 1'625'000;
constexpr long long kGameplayMicros = 1'750'000;
constexpr long long kBgaMicros = 1'700'000;
constexpr long long kPastInvisibleRenderMicros = 2'125'000;
constexpr std::uint64_t kCapturedEquivalenceFrameSerial = 3;
constexpr long long kInvisibleProbePlayedTime = 1'998'765;
constexpr int kBeforeCoverPercent = 0;
constexpr int kAfterCoverPercent = 24;
constexpr int kDraggedCoverPercent = 40;
constexpr std::string_view kBeatorajaCommit =
    "c2ed5db1a46145ed10790c3872f717e95b59db9d";

int failures = 0;

void expect(bool value, std::string_view message) {
  if (!value) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

double canonical(double value) {
  if (!std::isfinite(value)) {
    return value;
  }
  return std::round(value * 1'000'000.0) / 1'000'000.0;
}

std::string judgementName(Judgement judgement) {
  switch (judgement) {
  case PGreat:
    return "pgreat";
  case Great:
    return "great";
  case Good:
    return "good";
  case Bad:
    return "bad";
  case Poor:
    return "poor";
  case Kpoor:
    return "kpoor";
  case None:
  default:
    return "none";
  }
}

std::string submissionKindName(characterization::SubmissionKind kind) {
  using Kind = characterization::SubmissionKind;
  switch (kind) {
  case Kind::Background:
    return "background";
  case Kind::JudgeLine:
    return "judgeLine";
  case Kind::LogicalJudgeLine:
    return "logicalJudgeLine";
  case Kind::MeasureLine:
    return "measureLine";
  case Kind::NormalNote:
    return "normal";
  case Kind::InvisiblePrimitive:
    return "invisible";
  case Kind::Mine:
    return "mine";
  case Kind::LongBody:
    return "longBody";
  case Kind::LongTail:
    return "longTail";
  case Kind::LongHead:
    return "longHead";
  case Kind::ReplayGhostPrimitive:
    return "replayGhost";
  case Kind::ReplayMissPrimitive:
    return "replayMiss";
  case Kind::LaneBeamPass:
    return "laneBeamPass";
  case Kind::LaneCoverPass:
    return "laneCoverPass";
  case Kind::StartIndicatorPass:
    return "startIndicatorPass";
  case Kind::JudgementIndicatorPass:
    return "judgementIndicatorPass";
  case Kind::GaugePass:
    return "gaugePass";
  case Kind::HudPass:
    return "hudPass";
  case Kind::JudgementAccentBar:
    return "judgementAccentBar";
  case Kind::TouchPass:
    return "touchPass";
  }
  return "unknown";
}

std::string longBodyStateName(characterization::LongBodyState state) {
  using State = characterization::LongBodyState;
  switch (state) {
  case State::Off:
    return "off";
  case State::On:
    return "on";
  case State::Damage:
    return "damage";
  case State::None:
  default:
    return "none";
  }
}

std::string surfaceName(characterization::Surface surface) {
  return surface == characterization::Surface::Ui ? "ui" : "main";
}

std::string noteKindName(ChartVisualNoteKind kind) {
  switch (kind) {
  case ChartVisualNoteKind::Normal:
    return "normal";
  case ChartVisualNoteKind::Invisible:
    return "invisible";
  case ChartVisualNoteKind::Mine:
    return "mine";
  case ChartVisualNoteKind::LongHead:
    return "longHead";
  case ChartVisualNoteKind::LongBody:
    return "longBody";
  case ChartVisualNoteKind::LongTail:
    return "longTail";
  }
  return "unknown";
}

std::string longModeName(ChartLongNoteMode mode) {
  switch (mode) {
  case ChartLongNoteMode::CN:
    return "CN";
  case ChartLongNoteMode::HCN:
    return "HCN";
  case ChartLongNoteMode::LN:
  default:
    return "LN";
  }
}

struct SyntheticChartFixture {
  std::unique_ptr<bms_parser::Chart> chart =
      std::make_unique<bms_parser::Chart>();
  bms_parser::Note *probeNote = nullptr;
  bms_parser::Note *invisibleProbeNote = nullptr;

  SyntheticChartFixture() {
    chart->Meta.SHA256 = std::string(64, '7');
    chart->Meta.Title = "Synthetic Built-in 7K";
    // Keep the fixed golden heading independent of title/subtitle marquee
    // behavior (covered by ui_scale_tests).
    chart->Meta.SubTitle = "";
    chart->Meta.Artist = "AsoBMaShow";
    chart->Meta.Genre = "REDISTRIBUTABLE TEST";
    chart->Meta.Bpm = 120.0;
    chart->Meta.MinBpm = 120.0;
    chart->Meta.MaxBpm = 180.0;
    chart->Meta.MostPrevalentBpm = 120.0;
    chart->Meta.KeyMode = 7;
    chart->Meta.IsDP = false;
    chart->Meta.Rank = 3;
    chart->Meta.LnMode = 0;
    chart->Meta.Total = 100.0;
    chart->Meta.HasTotal = true;
    chart->Meta.TotalNotes = 12;
    chart->Meta.TotalLongNotes = 3;
    chart->Meta.TotalScratchNotes = 1;
    chart->Meta.TotalLandmineNotes = 1;
    chart->Meta.PlayLength = 4'500'000;
    chart->Meta.TotalLength = 4'500'000;

    auto *measure = new bms_parser::Measure();
    measure->Timing = 0;
    measure->Scale = 4.0;
    measure->Pos = 0.0;
    chart->Measures.push_back(measure);

    const auto addTimeline = [measure](long long micros, double beat,
                                       double bpm = 120.0,
                                       double scroll = 1.0,
                                       bool section = false) {
      auto *timeline = new bms_parser::TimeLine(16, false);
      timeline->Timing = micros;
      timeline->BeatPosition = beat;
      timeline->Bpm = bpm;
      timeline->Scroll = scroll;
      timeline->IsFirstInMeasure = section;
      measure->TimeLines.push_back(timeline);
      return timeline;
    };

    auto *section0 = addTimeline(0, 0.0, 120.0, 1.0, true);
    auto *normal0 = addTimeline(350'000, 0.7);
    auto *normal2 = addTimeline(650'000, 1.3);
    auto *lnHead = addTimeline(1'100'000, 2.2);
    auto *cnHead = addTimeline(1'350'000, 2.7);
    auto *scratch = addTimeline(1'550'000, 3.1);
    auto *hcnHead = addTimeline(1'700'000, 3.4);
    auto *invisible = addTimeline(2'000'000, 4.0);
    auto *mine = addTimeline(2'250'000, 4.5, 120.0, 1.0, true);
    auto *bpmChange = addTimeline(2'800'000, 5.6, 180.0);
    bpmChange->BpmChange = true;
    auto *stop = addTimeline(3'050'000, 6.1, 180.0);
    stop->StopLength = 28.8; // 200 ms at 180 BPM.
    auto *scrollChange = addTimeline(3'300'000, 6.6, 180.0, 0.5);
    scrollChange->ScrollChange = true;
    auto *bgaOnly = addTimeline(3'450'000, 6.9, 180.0, 0.5);
    bgaOnly->BgaBase = 1;
    auto *lnTail = addTimeline(3'600'000, 7.2, 180.0, 0.5);
    auto *cnTail = addTimeline(3'850'000, 7.7, 180.0, 0.5);
    auto *hcnTail = addTimeline(4'100'000, 8.2, 180.0, 0.5);
    auto *section1 = addTimeline(4'500'000, 9.0, 180.0, 0.5, true);

    (void)section0;
    normal0->SetNote(0, new bms_parser::Note(bms_parser::Parser::NoWav));
    normal2->SetNote(2, new bms_parser::Note(bms_parser::Parser::NoWav));
    scratch->SetNote(7, new bms_parser::Note(bms_parser::Parser::NoWav));
    invisibleProbeNote = new bms_parser::Note(bms_parser::Parser::NoWav);
    invisible->SetInvisibleNote(1, invisibleProbeNote);
    mine->SetLandmineNote(5, new bms_parser::LandmineNote(12.0F));
    probeNote = new bms_parser::Note(bms_parser::Parser::NoWav);
    mine->SetNote(0, probeNote);
    bpmChange->SetNote(1, new bms_parser::Note(bms_parser::Parser::NoWav));
    section1->SetNote(6, new bms_parser::Note(bms_parser::Parser::NoWav));

    addLongNote(lnHead, lnTail, 3, bms_parser::LongNoteType::LongNote,
                false);
    addLongNote(cnHead, cnTail, 4, bms_parser::LongNoteType::ChargeNote,
                true);
    addLongNote(hcnHead, hcnTail, 6,
                bms_parser::LongNoteType::HellChargeNote, false);
  }

  static void addLongNote(bms_parser::TimeLine *headTimeline,
                          bms_parser::TimeLine *tailTimeline, int lane,
                          bms_parser::LongNoteType type, bool holding) {
    auto *head = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
    auto *tail = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
    head->Tail = tail;
    tail->Head = head;
    head->IsHolding = holding;
    tail->IsHolding = holding;
    headTimeline->SetNote(lane, head);
    tailTimeline->SetNote(lane, tail);
  }
};

class Recorder final : public characterization::Recorder {
public:
  std::vector<characterization::FrameSnapshot> frames;
  std::vector<characterization::TimelineProjection> projections;
  std::vector<characterization::Submission> submissions;

  void beginFrame(const characterization::FrameSnapshot &frame) override {
    frames.push_back(frame);
  }

  void project(const characterization::TimelineProjection &projection) override {
    projections.push_back(projection);
  }

  void submit(const characterization::Submission &submission) override {
    submissions.push_back(submission);
  }
};

class SubmissionPhaseThrowingRecorder final
    : public characterization::Recorder {
public:
  bool reachedLaneBeamPass = false;

  void beginFrame(const characterization::FrameSnapshot &) override {}
  void project(const characterization::TimelineProjection &) override {}
  void submit(const characterization::Submission &submission) override {
    if (submission.kind == characterization::SubmissionKind::LaneBeamPass) {
      reachedLaneBeamPass = true;
      throw std::runtime_error("submission-phase characterization failure");
    }
  }
};

struct RenderTarget {
  bgfx::TextureHandle output = BGFX_INVALID_HANDLE;
  bgfx::TextureHandle readback = BGFX_INVALID_HANDLE;
  bgfx::FrameBufferHandle framebuffer = BGFX_INVALID_HANDLE;
};

RenderTarget createRenderTarget(uint64_t flags = BGFX_TEXTURE_RT) {
  RenderTarget target;
  target.output = bgfx::createTexture2D(
      kDrawableWidth, kDrawableHeight, false, 1, bgfx::TextureFormat::BGRA8,
      flags);
  target.readback = bgfx::createTexture2D(
      kDrawableWidth, kDrawableHeight, false, 1, bgfx::TextureFormat::BGRA8,
      BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
  if (bgfx::isValid(target.output)) {
    target.framebuffer = bgfx::createFrameBuffer(1, &target.output, false);
  }
  expect(bgfx::isValid(target.output) && bgfx::isValid(target.readback) &&
             bgfx::isValid(target.framebuffer),
         "headless Metal render/readback resources are created");
  return target;
}

void configureGeometryAndViews(bgfx::FrameBufferHandle framebuffer) {
  rendering::updateUIScale(kDrawableWidth, kDrawableHeight);
  rendering::widthScale = 1.0F;
  rendering::heightScale = 1.0F;

  float ortho[16];
  bx::mtxOrtho(ortho, 0.0F, static_cast<float>(rendering::window_width),
               static_cast<float>(rendering::window_height), 0.0F, 0.0F,
               100.0F, 0.0F, bgfx::getCaps()->homogeneousDepth);

  for (const auto view : rendering::kGameplayOutputViews) {
    bgfx::setViewFrameBuffer(view, framebuffer);
    bgfx::setViewRect(view, 0, 0, kDrawableWidth, kDrawableHeight);
  }
  bgfx::setViewFrameBuffer(rendering::readback_view, BGFX_INVALID_HANDLE);
  bgfx::setViewRect(rendering::readback_view, 0, 0, kDrawableWidth,
                    kDrawableHeight);
  bgfx::setViewTransform(rendering::clear_view, nullptr, ortho);
  bgfx::setViewTransform(rendering::final_view, nullptr, ortho);
  bgfx::setViewTransform(rendering::ui_view, nullptr, ortho);
  bgfx::setViewMode(rendering::clear_view, bgfx::ViewMode::Sequential);
  bgfx::setViewMode(rendering::main_view, bgfx::ViewMode::DepthAscending);
  bgfx::setViewMode(rendering::ui_view, bgfx::ViewMode::Sequential);
  bgfx::setViewMode(rendering::readback_view, bgfx::ViewMode::Sequential);
  bgfx::setViewClear(rendering::clear_view,
                     BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x070b12ffU, 1.0F,
                     0);

  constexpr float cameraDepth = 2.1F;
  constexpr float laneLookAtY = AppSettings::kDefaultLaneLength * 0.25F;
  const float laneAngle = bx::toRad(AppSettings::kDefaultLaneAngleDegrees);
  const bx::Vec3 at = {gameplay_geometry::kPlayAreaCenterX, laneLookAtY, 0.0F};
  const bx::Vec3 eye = {gameplay_geometry::kPlayAreaCenterX,
                        laneLookAtY - std::tan(laneAngle) * cameraDepth,
                        -cameraDepth};
  rendering::game_camera.edit()
      .setPosition(eye)
      .setLookAt(at)
      .setAspectRatio(static_cast<float>(rendering::window_width) /
                      static_cast<float>(rendering::window_height))
      .setNearClip(rendering::near_clip)
      .setFarClip(rendering::far_clip)
      .setViewRect(0, 0, kDrawableWidth, kDrawableHeight)
      .commit();
  rendering::game_camera.render(true);
  rendering::main_camera = &rendering::game_camera;
  rendering::applyViewOrder(rendering::blur_view_h, rendering::blur_view_v,
                            rendering::final_view);
}

PlayfieldPresentationConfig presentationConfig(int coverPercent) {
  return {
      .visibleTimeDurationMilliseconds = 2500,
      .visibleTimeUseMilliseconds = true,
      .hispeedFixMode = AppSettings::HiSpeedFixMode::Start,
      .playAreaWidth = AppSettings::kDefaultPlayAreaWidth,
      .laneBeamsEnabled = true,
      .laneCoverHispeedFactor =
          1.0F - static_cast<float>(coverPercent) / 100.0F,
      .laneBeamLengthPercent = 82,
      .noteStartPositionPercent = static_cast<float>(coverPercent),
      .laneBeamClockUsesRenderTime = true,
      .showInvisibleNotes = true,
      .judgementIndicatorEnabled = true,
      .judgementIndicatorY = 0.28F,
      .judgementIndicatorWidthScale = 1.1F,
      .judgementIndicatorHudMode = false,
      .judgementIndicatorRangeMilliseconds = 180,
      .judgementTextY = 0.34F,
      // Keep the characterized custom style independent of application defaults.
      .judgementTimingY = 0.65F,
      .judgementTextSizePercent = 100,
      .judgementTextBold = true,
      .judgementTimingSizePercent = 100,
      .judgementTimingBold = true,
      .pacemakerDiffY = 0.72F,
      .pacemakerDiffSizePercent = 100,
      .pacemakerDiffBold = true,
      .judgementCounterEnabled = true,
      .judgementCounterPosition =
          AppSettings::JudgementCounterPosition::Right,
      .fastSlowCriteria =
          AppSettings::JudgementTimingDisplayCriteria::GreatOrBelow,
      .millisecondsCriteria =
          AppSettings::JudgementTimingDisplayCriteria::GreatOrBelow,
      .gaugeBarPosition = AppSettings::GaugeBarPosition::Right,
      .touchVisualizationEnabled = true,
      .replayGhostRenderingEnabled = false,
  };
}

PlayfieldAuthorityUpdate authorityFor(const bms_parser::Chart &chart,
                                      int coverPercent) {
  PlayfieldAuthorityUpdate authority;
  authority.currentBpm = 120.0;
  authority.judgementCounters = {
      {PGreat, 17}, {Great, 5}, {Good, 1}, {Bad, 0}, {Poor, 0}, {Kpoor, 0}};
  authority.comboBreak = 2;
  authority.gaugeType = GaugeType::Hard;
  authority.gaugeAutoShift = GaugeAutoShiftMode::SurvivalToGroove;
  authority.currentGauge = 64.5F;
  authority.gaugeRules = compileGameplayGaugeRules(
      kDefaultGameplayRuleset, chart.Meta, GaugeProfile::Standard);
  authority.pacemakerTarget = {.enabled = true,
                               .label = "AA",
                               .finalScore = 180000,
                               .maxScore = 200000,
                               .totalNotes = chart.Meta.TotalNotes};
  authority.pacemakerStatus = {.enabled = true,
                               .label = "AA",
                               .currentScore = 123456,
                               .targetScore = 123444,
                               .finalTargetScore = 180000,
                               .maxScore = 200000,
                               .delta = 12,
                               .playedNotes = 24,
                               .totalNotes = chart.Meta.TotalNotes};
  authority.playOptionLabel = "MIRROR / HARD";
  authority.autoPlayMarkVisible = true;
  authority.startLaneIndicators = {7, 0};
  authority.startLaneIndicatorsVisible = true;
  authority.laneCoverPercent = coverPercent;
  authority.laneCoverEnabled = true;
  authority.resetLaneCoverVisibleTimeReference = true;
  return authority;
}

void applyAuthority(BMSRenderer &renderer,
                    const PlayfieldAuthorityUpdate &authority) {
  renderer.setCurrentBpm(authority.currentBpm);
  renderer.setJudgementCounters(authority.judgementCounters,
                                authority.comboBreak);
  renderer.setGaugeStatus(authority.gaugeType, authority.gaugeAutoShift,
                          authority.currentGauge, authority.gaugeRules);
  renderer.setPacemakerTarget(authority.pacemakerTarget);
  renderer.setPacemakerStatus(authority.pacemakerStatus);
  renderer.setPlayOptionStatus(authority.playOptionLabel);
  renderer.setAutoPlayMarkVisible(authority.autoPlayMarkVisible);
  renderer.setStartLaneIndicators(authority.startLaneIndicators);
  renderer.setStartLaneIndicatorsVisible(
      authority.startLaneIndicatorsVisible);
  renderer.applyLaneCoverState(
      authority.laneCoverPercent,
      authority.resetLaneCoverVisibleTimeReference);
}

struct ScenarioResult {
  struct ParserNoteState {
    bool isDead = false;
    bool isPlayed = false;
    long long playedTime = 0;

    bool operator==(const ParserNoteState &) const = default;
  };

  int coverPercent = 0;
  Recorder recorder;
  PlayfieldVisualState state;
  PlayfieldProjectionResult projection;
  ParserNoteState invisibleBeforeRender;
  ParserNoteState invisibleAfterRender;
  Json chart;
  std::array<std::pair<float, float>, 4> touchBounds{};
  bool hasTouchBounds = false;
  std::optional<float> handleGrabOffset;
  int draggedCoverPercent = 0;
  float dragRenderX = 0.0F;
  float dragRenderY = 0.0F;
  std::vector<std::uint8_t> rgba;
};

enum class ScenarioRenderPath {
  Legacy,
  Captured,
};

std::vector<bms_parser::Note *>
chartVisualNoteSources(const bms_parser::Chart &chart) {
  std::vector<bms_parser::Note *> result;
  for (const auto *measure : chart.Measures) {
    if (measure == nullptr) {
      continue;
    }
    for (const auto *timeline : measure->TimeLines) {
      if (timeline == nullptr) {
        continue;
      }
      const auto append = [&result](const auto &notes) {
        for (auto *note : notes) {
          if (note != nullptr) {
            result.push_back(note);
          }
        }
      };
      append(timeline->Notes);
      append(timeline->InvisibleNotes);
      append(timeline->LandmineNotes);
    }
  }
  return result;
}

std::vector<NotePresentationState>
captureNoteStates(const bms_parser::Chart &chart,
                  const PlayfieldChartVisualModel &model,
                  long long visualTimeMicros) {
  const auto sources = chartVisualNoteSources(chart);
  expect(sources.size() == model.notes.size(),
         "the immutable snapshot covers every parser-backed visual note");

  std::vector<NotePresentationState> result;
  const std::size_t noteCount = std::min(sources.size(), model.notes.size());
  result.reserve(noteCount);
  for (std::size_t index = 0; index < noteCount; ++index) {
    const auto *source = sources[index];
    const auto &note = model.notes[index];
    NotePresentationState state{
        .id = note.id,
        .judged = source->IsPlayed,
        .dead = source->IsDead,
        .playedTimeMicros = source->IsPlayed ? source->PlayedTime
                                             : kPlayfieldTimestampOff,
    };
    if (const auto *longNote =
            dynamic_cast<const bms_parser::LongNote *>(source);
        longNote != nullptr) {
      const auto *head = longNote->IsTail() && longNote->Head != nullptr
                             ? longNote->Head
                             : longNote;
      const bool headReachedJudge =
          head->IsPlayed || head->IsDead ||
          (head->Timeline != nullptr &&
           head->Timeline->Timing <= visualTimeMicros);
      state.longReactive = false;
      state.longActive = head->IsHolding;
      state.longDamaged =
          note.longNoteMode == ChartLongNoteMode::HCN &&
          headReachedJudge && !state.longActive;
    }
    result.push_back(state);
  }
  return result;
}

ScenarioResult::ParserNoteState
parserNoteState(const bms_parser::Note &note) {
  return {
      .isDead = note.IsDead,
      .isPlayed = note.IsPlayed,
      .playedTime = note.PlayedTime,
  };
}

Json chartJson(const PlayfieldChartVisualModel &model) {
  Json timelines = Json::array();
  for (const auto &timeline : model.timelines) {
    timelines.push_back({
        {"id", timeline.id},
        {"timeMicros", timeline.timeMicros},
        {"beat", canonical(timeline.beat)},
        {"bpm", canonical(timeline.bpm)},
        {"stopMicros", timeline.stopMicros},
        {"scroll", canonical(timeline.scrollRate)},
        {"section", timeline.sectionLine},
        {"bgaOnly", timeline.bgaOnly},
    });
  }

  Json notes = Json::array();
  for (const auto &note : model.notes) {
    notes.push_back({
        {"id", note.id},
        {"timelineId", note.timelineId},
        {"lane", note.lane},
        {"kind", noteKindName(note.kind)},
        {"longMode", longModeName(note.longNoteMode)},
        {"pairId", note.pairId},
    });
  }

  return {
      {"sha256", model.chartSha256},
      {"keyMode", 7},
      {"laneOrder", model.laneOrder},
      {"baseBpm", 120.0},
      {"timelines", std::move(timelines)},
      {"notes", std::move(notes)},
  };
}

std::vector<std::uint8_t> readPixels(const RenderTarget &target) {
  bgfx::blit(rendering::readback_view, target.readback, 0, 0, target.output);
  std::uint32_t currentFrame = bgfx::frame();
  const auto byteCount = static_cast<std::size_t>(kDrawableWidth) * kDrawableHeight * 4U;
  // Debug libc++ constructs vector(size) one byte at a time. The readback
  // buffer needs bulk initialization, not millions of allocator callbacks.
  auto bgra = std::make_unique_for_overwrite<std::uint8_t[]>(byteCount);
  std::memset(bgra.get(), 0, byteCount);
  const std::uint32_t expectedFrame =
      bgfx::readTexture(target.readback, bgra.get());
  expect(expectedFrame != std::numeric_limits<std::uint32_t>::max(),
         "headless Metal pixel readback is scheduled");
  for (unsigned guard = 0; currentFrame < expectedFrame && guard < 16;
       ++guard) {
    currentFrame = bgfx::frame();
  }
  expect(currentFrame >= expectedFrame,
         "headless Metal pixel readback completes");
  auto *pixels = bgra.get();
  for (std::size_t offset = 0; offset < byteCount; offset += 4U) {
    const auto blue = pixels[offset];
    pixels[offset] = pixels[offset + 2U];
    pixels[offset + 2U] = blue;
  }
  return {pixels, pixels + byteCount};
}

ScenarioResult renderScenario(
    const RenderTarget &target, int coverPercent, bool capturePixels,
    ScenarioRenderPath renderPath = ScenarioRenderPath::Legacy,
    long long visualTimeMicros = kRenderMicros,
    std::uint64_t frameSerial = 0,
    bool seedPastInvisibleProbe = false,
    bool primeRendererTraversal = false, bool scratchOnRight = false,
    const built_in_notes::ModeStyles &noteStyles = {},
    built_in_judge_line::Style judgeLineStyle = {}, bool scratchMineProbe = false,
    built_in_lane::Style laneStyle = {}) {
  configureGeometryAndViews(target.framebuffer);
  bgfx::touch(rendering::clear_view);

  SyntheticChartFixture fixture;
  if (scratchMineProbe) {
    for (auto *timeline : fixture.chart->Measures.front()->TimeLines)
      if (timeline->Timing == 2'250'000)
        timeline->SetLandmineNote(7, new bms_parser::LandmineNote(12.0F));
  }
  if (seedPastInvisibleProbe) {
    fixture.invisibleProbeNote->IsDead = false;
    fixture.invisibleProbeNote->IsPlayed = true;
    fixture.invisibleProbeNote->PlayedTime = kInvisibleProbePlayedTime;
  }
  const PlayfieldChartVisualModel model =
      buildPlayfieldChartVisualModel(*fixture.chart, 0);
  PlayfieldVisualStateStore store(model);
  ScenarioResult result;
  result.coverPercent = coverPercent;
  result.chart = chartJson(model);

  auto configuration = presentationConfig(coverPercent);
  configuration.scratchLaneOnRight = scratchOnRight;
  configuration.builtInNotes = built_in_notes::snapshotModeStyles(noteStyles);
  configuration.builtInJudgeLine = judgeLineStyle;
  configuration.builtInLane = laneStyle;
  const auto authority = authorityFor(*fixture.chart, coverPercent);
  store.setConfiguration(configuration);
  store.applyAuthorityUpdate(authority);
  store.setSceneStartMicros(100'000);
  store.setPlayStartMicros(250'000);

  Judge judge(fixture.chart->Meta.Rank);
  rendering::UiBatchRenderer uiBatchRenderer;
  {
    BMSRenderer renderer(fixture.chart.get(), judge.timingWindows,
                         configuration.visibleTimeDurationMilliseconds, true);
    renderer.setCharacterizationRecorder(&result.recorder);
    const PlayfieldJudgeEventClock judgeClock{
        .songTimeMicros = kGameplayMicros,
        .visualTimeMicros = kRenderMicros,
        .bgaTimeMicros = kBgaMicros,
    };
    if (renderPath == ScenarioRenderPath::Legacy) {
      renderer.configure(configuration);
      applyAuthority(renderer, authority);

      PlayfieldPresentationEventFanout fanout(store, renderer);
      fanout.onLanePressed(4, JudgeResult(PGreat, -250), 1'575'000);
      fanout.onLaneReleased(4, 1'600'000);
      fanout.onJudge(JudgeResult(Great, 1'500), 24, 123456, judgeClock, true);
      renderer.setLiveTouchPoint(42, ReplayTouchAction::Down, 0.33F, 0.72F,
                                 1'600'000);
    } else {
      store.onLanePressed(4, JudgeResult(PGreat, -250), 1'575'000);
      store.onLaneReleased(4, 1'600'000);
      store.onJudge(JudgeResult(Great, 1'500), 24, 123456, judgeClock, true);
    }
    store.setLiveTouchPoint(42, ReplayTouchAction::Down, 0.33F, 0.72F,
                            1'600'000);
    if (primeRendererTraversal) {
      const PlayfieldFrameClock warmupClock{
          .serial = 1,
          .visualTimeMicros = kRenderMicros,
          .gameplayTimeMicros = kGameplayMicros,
          .replayTouchTimeMicros = kRenderMicros,
          .bgaTimeMicros = kBgaMicros,
      };
      uiBatchRenderer.beginFrame();
      RenderContext warmupContext(uiBatchRenderer);
      {
        RenderContext::UiBatchScope uiBatchScope(warmupContext);
        if (renderPath == ScenarioRenderPath::Captured) {
          store.setNoteStates(
              captureNoteStates(*fixture.chart, model, kRenderMicros));
          const PlayfieldVisualState warmupState = store.capture(warmupClock);
          renderer.configure(warmupState.configuration);
          PlayfieldProjection projector;
          const PlayfieldProjectionResult warmupProjection = projector.project(
              model, warmupState,
              {.includeInvisibleNotes =
                   warmupState.configuration.showInvisibleNotes,
               .latePoorTimingMicros = renderer.projectionLatePoorTimingMicros(),
               .builtInTraversal = renderer.builtInProjectionTraversal()});
          renderer.render(warmupContext, warmupState, warmupProjection);
        } else {
          renderer.render(warmupContext, warmupClock.visualTimeMicros,
                          warmupClock.replayTouchTimeMicros);
        }
      }
      bgfx::frame();
      result.recorder = {};
      bgfx::touch(rendering::clear_view);
    }

    store.setNoteStates(captureNoteStates(*fixture.chart, model,
                                          visualTimeMicros));

    const PlayfieldFrameClock frameClock{
        .serial = frameSerial != 0
                      ? frameSerial
                      : (coverPercent == kBeforeCoverPercent ? 1U : 2U),
        .visualTimeMicros = visualTimeMicros,
        .gameplayTimeMicros = kGameplayMicros,
        .replayTouchTimeMicros = visualTimeMicros,
        .bgaTimeMicros = kBgaMicros,
    };
    const PlayfieldVisualState capturedState = store.capture(frameClock);
    result.state = capturedState;
    result.invisibleBeforeRender =
        parserNoteState(*fixture.invisibleProbeNote);

    uiBatchRenderer.beginFrame();
    RenderContext context(uiBatchRenderer);
    {
      RenderContext::UiBatchScope uiBatchScope(context);
      if (renderPath == ScenarioRenderPath::Captured) {
        // Projection freezes the renderer's own cutoff and incremental forward
        // geometry; GamePlayScene uses this same value-returning API.
        renderer.configure(capturedState.configuration);
        PlayfieldProjection projector;
        const PlayfieldProjectionResult capturedProjection = projector.project(
            model, capturedState,
            {.includeInvisibleNotes =
                 capturedState.configuration.showInvisibleNotes,
             .latePoorTimingMicros = renderer.projectionLatePoorTimingMicros(),
             .builtInTraversal = renderer.builtInProjectionTraversal()});
        result.projection = capturedProjection;
        renderer.render(context, capturedState, capturedProjection);
      } else {
        renderer.render(context, frameClock.visualTimeMicros,
                        frameClock.replayTouchTimeMicros);
      }
    }
    result.invisibleAfterRender =
        parserNoteState(*fixture.invisibleProbeNote);

    const auto touchBounds = renderer.gameplayTouchBoundsUi();
    if (touchBounds.has_value()) {
      result.touchBounds = *touchBounds;
      result.hasTouchBounds = true;
    }

    if (!result.recorder.frames.empty()) {
      const auto &frame = result.recorder.frames.back();
      const float handleCenterX = frame.laneCoverHandle.x +
                                  frame.laneCoverHandle.width * 0.5F;
      const float handleCenterY = frame.laneCoverHandle.y +
                                  frame.laneCoverHandle.height * 0.5F;
      const bx::Vec3 handleScreen =
          rendering::game_camera.project({handleCenterX, handleCenterY, 0.0F});
      result.handleGrabOffset =
          renderer.laneCoverHandleGrabOffset(handleScreen.x, handleScreen.y);

      const float laneHeight = frame.upperBound - frame.judgeY;
      const float targetY =
          frame.judgeY + laneHeight * (1.0F - kDraggedCoverPercent / 100.0F);
      const bx::Vec3 targetScreen = rendering::game_camera.project(
          {handleCenterX, targetY, 0.0F});
      result.dragRenderX = targetScreen.x;
      result.dragRenderY = targetScreen.y;
      result.draggedCoverPercent = renderer.dragLaneCoverHandleTo(
          targetScreen.x, targetScreen.y, 0.0F);
    }

    if (capturePixels) {
      result.rgba = readPixels(target);
    } else {
      bgfx::frame();
    }
  }
  bgfx::frame();
  return result;
}

struct PresentationInput {
  PlayfieldVisualState state;
  PlayfieldProjectionResult projection;
};

class PresentationStateFixture {
public:
  SyntheticChartFixture chartFixture;
  PlayfieldChartVisualModel model;
  PlayfieldVisualStateStore store;
  Judge judge;
  Recorder recorder;
  BMSRenderer renderer;

  PresentationStateFixture()
      : model(buildPlayfieldChartVisualModel(*chartFixture.chart, 0)),
        store(model), judge(chartFixture.chart->Meta.Rank),
        renderer(chartFixture.chart.get(), judge.timingWindows,
                 presentationConfig(kAfterCoverPercent)
                     .visibleTimeDurationMilliseconds,
                 true) {
    const auto configuration = presentationConfig(kAfterCoverPercent);
    store.setConfiguration(configuration);
    store.applyAuthorityUpdate(
        authorityFor(*chartFixture.chart, kAfterCoverPercent));
    store.setSceneStartMicros(100'000);
    store.setPlayStartMicros(250'000);
    renderer.setCharacterizationRecorder(&recorder);
  }

  PresentationInput input(std::uint64_t frameSerial) {
    store.setNoteStates(captureNoteStates(*chartFixture.chart, model,
                                          kPastInvisibleRenderMicros));
    const PlayfieldVisualState state = store.capture({
        .serial = frameSerial,
        .visualTimeMicros = kPastInvisibleRenderMicros,
        .gameplayTimeMicros = kGameplayMicros,
        .replayTouchTimeMicros = kPastInvisibleRenderMicros,
        .bgaTimeMicros = kBgaMicros,
    });
    PlayfieldProjection projector;
    PlayfieldProjectionResult projection = projector.project(
        model, state,
        {.includeInvisibleNotes = state.configuration.showInvisibleNotes,
         .latePoorTimingMicros = renderer.projectionLatePoorTimingMicros(),
         .builtInTraversal = renderer.projectionTraversal()});
    return {.state = state, .projection = std::move(projection)};
  }
};

void verifyRadialGradientPixels(const RenderTarget &target, bool multisampled = false) {
  const auto render = [&](bool reference, int fanCount) {
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    rendering::SimpleBatchRenderer batch;
    batch.setSubmitView(rendering::ui_view);
    batch.begin();
    // Include subpixel radii, translucent centers, overlap and enough fans to
    // cross the batch index limit. Index reuse must not alter the gradient.
    for (int i = 0; i < fanCount; ++i) {
      const float x = 100 + (i % 10) * 95.0F;
      const float y = 100 + (i % 4) * 120.0F;
      const float radius = i % 3 == 0 ? 0.3F : i % 3 == 1 ? 17.5F : 54.0F;
      const uint32_t center = 0x0800BFFF, edge = 0x0000BFFF;
      if (!reference) {
        batch.addRadialGradientCircle(x, y, radius, center, edge);
      } else {
        for (int j = 0; j < 32; ++j) {
          const float a = 2 * std::numbers::pi_v<float> * j / 32;
          const float b = 2 * std::numbers::pi_v<float> * (j + 1) / 32;
          batch.addTriangleColors(x, y, x + std::cos(a) * radius,
              y + std::sin(a) * radius, x + std::cos(b) * radius,
              y + std::sin(b) * radius, center, edge, edge);
        }
      }
    }
    batch.end();
    return readPixels(target);
  };
  for (const int count : {3, 700}) {
    const auto indexed = render(false, count), reference = render(true, count);
    int maximumDifference = 0;
    for (std::size_t i = 0; i < indexed.size(); ++i) {
      maximumDifference = std::max(maximumDifference,
          std::abs(int(indexed[i]) - int(reference[i])));
    }
    // Metal MSAA can round indexed geometry differently despite byte-identical
    // expanded triangle streams. Permit one channel step for isolated fans,
    // and three for the hundreds of overlapping glows in the rollover case.
    const int tolerance = multisampled ? (count == 3 ? 1 : 3) : 0;
    expect(maximumDifference <= tolerance,
           "indexed radial gradients preserve pixels within MSAA rounding bounds");
  }
}

void verifyInvisibleBeamUpload(const RenderTarget &target) {
  const auto uploaded = [&](long long releasedAgo) {
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    SyntheticChartFixture fixture;
    Judge judge(fixture.chart->Meta.Rank);
    BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 2500, false);
    renderer.configure(presentationConfig(0));
    renderer.onLanePressed(0, JudgeResult(None, 0), kRenderMicros - 200000);
    renderer.onLaneReleased(0, kRenderMicros - releasedAgo);
    const auto capacity = bgfx::getCaps()->limits.maxTransientVbSize /
                          sizeof(rendering::PosColorVertex);
    const auto before = bgfx::getAvailTransientVertexBuffer(
        capacity, rendering::PosColorVertex::ms_decl);
    rendering::UiBatchRenderer batch;
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      renderer.render(context, kRenderMicros, kRenderMicros);
    }
    const auto count = before - bgfx::getAvailTransientVertexBuffer(
        capacity, rendering::PosColorVertex::ms_decl);
    (void)readPixels(target);
    return count;
  };
  // At 199 ms the float fade is positive but alpha truncates to byte zero;
  // at 200 ms the lifetime guard removes the beam entirely.
  expect(uploaded(199000) == uploaded(200000),
         "packed-zero-alpha beams use no additional transient vertices");
}

void verifyCoveredBeamPixels(const RenderTarget &target) {
  const std::array<lane_cover::State, 4> covers{{
      {},
      {.laneCoverPercent = 45, .laneCoverEnabled = true},
      {.laneCoverPercent = 35, .laneCoverEnabled = true,
       .liftEnabled = true, .liftRatio = 0.2F,
       .hiddenEnabled = true, .hiddenRatio = 0.25F},
      {.laneCoverPercent = 80, .laneCoverEnabled = true,
       .hiddenEnabled = true, .hiddenRatio = 0.6F}}};
  for (std::size_t scenario = 0; scenario < covers.size(); ++scenario) {
    const auto render = [&](bool reference) {
      configureGeometryAndViews(target.framebuffer);
      bgfx::touch(rendering::clear_view);
      SyntheticChartFixture fixture;
      Judge judge(fixture.chart->Meta.Rank);
      BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 2500, false);
      Recorder recorder;
      renderer.setCharacterizationRecorder(&recorder);
      auto config = presentationConfig(0);
      config.laneBeamsEnabled = !reference;
      config.laneBeamLengthPercent = scenario == 1 ? 65 : 100;
      renderer.configure(config);
      // Nonzero viewport origin and both flat/pitched camera projections.
      const float angle = scenario % 2 ? 13.4F : 0.0F;
      rendering::game_camera.edit()
          .setPosition({4, 2 - std::tan(bx::toRad(angle)) * 2.1F, -2.1F})
          .setLookAt({4, 2, 0}).setFov(120)
          .setViewRect(13, 17, kDrawableWidth - 26, kDrawableHeight - 34).commit();
      rendering::game_camera.render(true);
      renderer.applyLaneCoverState(covers[scenario], true);
      for (int lane : fixture.chart->Meta.GetTotalLaneIndices())
        renderer.onLanePressed(lane, JudgeResult(None, 0), kRenderMicros);
      rendering::UiBatchRenderer uiBatch;
      uiBatch.beginFrame();
      RenderContext context(uiBatch);
      {
        RenderContext::UiBatchScope scope(context);
        renderer.render(context, kRenderMicros, kRenderMicros);
      }
      const auto &frame = recorder.frames.back();
      const auto clip = lane_beam::coverScissor(rendering::game_camera,
          frame.playAreaLeftX, frame.playAreaWidth, frame.judgeY,
          frame.upperBound, frame.noteVisibleUpperBound, covers[scenario]);
      if (scenario == 0) {
        expect(!clip, "uncovered beams do not introduce a scissor");
      } else {
        expect(clip && clip->height < rendering::game_camera.getViewHeight(),
               "opaque covers restrict the beam's drawable-pixel region");
      }
      if (reference) {
        // Original uncut beam quads, submitted at their original sorted depth.
        rendering::SimpleBatchRenderer beams;
        beams.setSubmitDepth(gameplay_note_submission_order::kLaneBeamDepth);
        beams.begin();
        const auto laneCount = fixture.chart->Meta.GetTotalLaneIndices().size();
        for (std::size_t i = 0; i < laneCount; ++i) {
          beams.addRectVerticalGradient(frame.playAreaLeftX + i * frame.noteRenderWidth,
              frame.judgeY, frame.noteRenderWidth,
              (frame.upperBound - frame.judgeY) * (config.laneBeamLengthPercent / 100.0F),
              Color(255, 255, 255, 51).toABGR(), Color(255, 255, 255, 0).toABGR());
        }
        beams.end();
      }
      // A later draw outside the clipped lane window catches leaked scissors.
      rendering::SimpleBatchRenderer marker;
      marker.setSubmitView(rendering::ui_view);
      marker.begin();
      marker.addRect(20, 20, 15, 15, 0xFF66BBFF);
      marker.end();
      return readPixels(target);
    };
    expect(render(false) == render(true),
           "covered beam clipping preserves the uncut gradient and later draws");
  }
}

void verifyKeybombVertexReuse(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  bgfx::touch(rendering::clear_view);
  rendering::SimpleBatchRenderer batch;
  batch.begin();
  const auto capacity = bgfx::getCaps()->limits.maxTransientVbSize /
                        sizeof(rendering::PosColorVertex);
  const auto available = [&] {
    return bgfx::getAvailTransientVertexBuffer(capacity,
                                               rendering::PosColorVertex::ms_decl);
  };
  const auto before = available();
  keybomb::draw(batch, {PGreat, 0}, 80000, 4, 0, 2, {});
  batch.end();
  const auto uploaded = before - available();
  expect(uploaded > 0 && uploaded <= 380,
         "PGREAT shares glow vertices within its transient upload budget");
  (void)readPixels(target);
}

void verifyRoundedRectangleSamples(const RenderTarget &target) {
  const auto render = [&](bool reference) {
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    rendering::SimpleBatchRenderer batch;
    batch.setSubmitView(rendering::ui_view);
    batch.begin();
    constexpr std::array<float, 21> radii{
        0, 0.5F, 1, 16, 17, 20, 21, 24, 25, 28, 29,
        32, 33, 36, 37, 40, 41, 44, 45, 48, 60};
    constexpr float pi = 3.14159265358979323846F;
    constexpr float width = 112, height = 104;
    const auto color = Color(51, 190, 255, 160).toABGR();
    for (std::size_t shape = 0; shape < radii.size(); ++shape) {
      const float x = 80 + static_cast<float>(shape % 7) * 145;
      const float y = 80 + static_cast<float>(shape / 7) * 145;
      const float radius = std::min(radii[shape], std::min(width, height) * 0.5F);
      if (!reference) {
        batch.addRoundedRect(x, y, width, height, radii[shape], color);
      } else if (radius <= 0.5F) {
        batch.addRect(x, y, width, height, color);
      } else {
        // Independent reference to the former per-call tessellation: all
        // segment-count boundaries, clamping and corner endpoints are covered.
        const int segments = std::clamp(static_cast<int>(std::ceil(radius / 4.0F)), 4, 12);
        std::array<std::pair<float, float>, 52> ring;
        std::size_t count = 0;
        const auto corner = [&](float cx, float cy, float start) {
          for (int i = 0; i <= segments; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(segments);
            const float angle = start + t * (pi * 0.5F);
            ring[count++] = {cx + std::cos(angle) * radius,
                             cy + std::sin(angle) * radius};
          }
        };
        corner(x + width - radius, y + radius, -pi * 0.5F);
        corner(x + width - radius, y + height - radius, 0);
        corner(x + radius, y + height - radius, pi * 0.5F);
        corner(x + radius, y + radius, pi);
        for (std::size_t i = 0; i < count; ++i) {
          const auto &a = ring[i];
          const auto &b = ring[(i + 1) % count];
          batch.addTriangle(x + width * 0.5F, y + height * 0.5F,
                            a.first, a.second, b.first, b.second, color);
        }
      }
    }
    batch.end();
    return readPixels(target);
  };
  expect(render(false) == render(true),
         "cached rounded-rectangle samples match original tessellation pixels");
}

void verifyCapturedTouchesAvoidReconstruction() {
  PresentationStateFixture fixture;
  fixture.renderer.setCharacterizationRecorder(nullptr);
  auto frame = fixture.input(1);
  std::uint64_t serial = 1;
  const auto prepare = [&] {
    frame.state.clock.serial = ++serial;
    frame.projection.frameSerial = serial;
    return fixture.renderer.prepareFrame(frame.state, frame.projection);
  };
  const auto allocationsFor = [&](int count, bool visible) {
    frame.state.configuration.touchVisualizationEnabled = visible;
    frame.state.touches.clear();
    for (int i = 0; i < count; ++i) {
      frame.state.touches.push_back({.fingerId = i,
                                    .action = ReplayTouchAction::Down,
                                    .normalizedX = 0.25F,
                                    .normalizedY = 0.75F,
                                    .songTimeMicros = kRenderMicros});
    }
    expect(prepare() == PresentationFrameOutcome::Ready,
           "touch allocation fixture prepares its warm frame");
    std::size_t countAllocations = 0;
    PresentationFrameOutcome outcome;
    {
      test_support::AllocationSizeObserver observer;
      outcome = prepare();
      countAllocations = observer.count();
    }
    expect(outcome == PresentationFrameOutcome::Ready,
           "touch allocation fixture prepares its measured frame");
    return countAllocations;
  };
  for (bool visible : {false, true}) {
    const auto one = allocationsFor(1, visible);
    const auto many = allocationsFor(32, visible);
    expect(many <= one,
           "captured touches add no per-touch reconstruction allocations");
  }
}

void verifyCapturedTouchSnapshotRendering(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  PresentationStateFixture fixture;
  fixture.renderer.setCharacterizationRecorder(nullptr);
  auto frame = fixture.input(1);
  frame.state.configuration.touchVisualizationEnabled = true;
  const auto render = [&](ReplayTouchAction action, bool visible,
                          long long eventMicros) {
    ++frame.state.clock.serial;
    frame.projection.frameSerial = frame.state.clock.serial;
    frame.state.configuration.touchVisualizationEnabled = visible;
    frame.state.touches = {{.fingerId = 42,
                           .action = action,
                           .normalizedX = 0.2F,
                           .normalizedY = 0.7F,
                           .songTimeMicros = eventMicros}};
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    RenderContext context;
    fixture.renderer.render(context, frame.state, frame.projection);
    return readPixels(target);
  };
  const auto time = frame.state.clock.replayTouchTimeMicros;
  (void)render(ReplayTouchAction::Down, true, time);
  const auto down = render(ReplayTouchAction::Down, true, time);
  const auto move = render(ReplayTouchAction::Move, true, time);
  const auto hidden = render(ReplayTouchAction::Move, false, time);
  const auto shown = render(ReplayTouchAction::Move, true, time);
  expect(down == move && move == shown && move != hidden,
         "held Move snapshots stay visible across hide/show without a new Down");
  const auto released = render(ReplayTouchAction::Up, true, time - 90'000);
  const auto cancelled = render(ReplayTouchAction::Cancel, true, time - 90'000);
  const auto expired = render(ReplayTouchAction::Up, true, time - 180'001);
  expect(released == cancelled && released != hidden && released != down &&
             expired == hidden,
         "captured release/cancel markers preserve fading and expiration");
}

void verifySkinFallbackKeepsSpanningHolds(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  PresentationStateFixture fixture;
  const auto input = fixture.input(1);
  fixture.renderer.configure(input.state.configuration);
  applyAuthority(fixture.renderer, input.state.authority);
  PlayfieldProjection projector;
  const auto skin = projector.project(fixture.model, input.state, {
      .latePoorTimingMicros = fixture.renderer.projectionLatePoorTimingMicros(),
      .buildBuiltInPlan = false,
      .builtInTraversal = fixture.renderer.projectionTraversal()});
  expect(skin.builtInPlan.nextStartRetainedOrdinal > 3 && skin.longNotes.size() == 3,
         "skin traversal passed the first hold while its tail is still off screen");
  fixture.renderer.advanceRetainedTimelineCursor(skin.builtInPlan.nextStartRetainedOrdinal);
  rendering::UiBatchRenderer batch;
  for (int frame = 0; frame < 2; ++frame) {
    bgfx::touch(rendering::clear_view);
    fixture.recorder = {};
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      fixture.renderer.render(context, kPastInvisibleRenderMicros, kPastInvisibleRenderMicros);
    }
    expect(std::ranges::count_if(fixture.recorder.submissions, [](const auto &submission) {
             return submission.kind == characterization::SubmissionKind::LongBody &&
                    submission.lane == 3;
           }) == 1,
           "a fallback to parser traversal keeps one copy of the offscreen hold");
    bgfx::frame();
  }
}

void verifyTimelineMembershipDoesNotAllocatePerRow(const RenderTarget &target) {
  PresentationStateFixture fixture;
  fixture.renderer.setCharacterizationRecorder(nullptr);
  auto frame = fixture.input(1);
  const auto small = frame.projection.builtInPlan.traversedTimelineOrdinals;
  auto large = small;
  for (std::uint32_t ordinal = 10000; ordinal < 10256; ++ordinal) {
    large.push_back(ordinal);
  }
  large.push_back(kNoRetainedTimelineOrdinal);
  std::ranges::sort(large);
  auto unordered = large;
  std::ranges::reverse(unordered);
  if (!small.empty()) unordered.push_back(small.front());
  RenderContext context;
  std::uint64_t serial = 100;
  const auto render = [&](const std::vector<std::uint32_t> &ordinals) {
    frame.state.clock.serial = ++serial;
    frame.projection.frameSerial = serial;
    frame.projection.builtInPlan.traversedTimelineOrdinals = ordinals;
    expect(fixture.renderer.prepareFrame(frame.state, frame.projection) ==
               PresentationFrameOutcome::Ready,
           "timeline allocation fixture prepares outside the measured render");
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    std::size_t count = 0;
    PresentationFrameResult result;
    {
      test_support::AllocationSizeObserver allocations;
      result = fixture.renderer.render(context);
      count = allocations.count();
    }
    expect(result.outcome == PresentationFrameOutcome::Ready,
           "timeline allocation fixture renders its prepared frame");
    return std::pair{count, readPixels(target)};
  };
  (void)render(small);
  const auto [smallCount, expectedPixels] = render(small);
  (void)render(large);
  const auto [largeCount, largePixels] = render(large);
  (void)render(unordered);
  const auto [unorderedCount, unorderedPixels] = render(unordered);
  std::cout << "Built-in render allocations, " << small.size() << " / "
            << large.size() << " / unordered rows: " << smallCount << " / "
            << largeCount << " / " << unorderedCount << '\n';
  expect(largeCount <= smallCount && unorderedCount <= smallCount,
         "warm timeline membership adds no per-row render allocations");
  expect(expectedPixels == largePixels && expectedPixels == unorderedPixels,
         "duplicate, unordered, absent and sentinel ordinals preserve built-in pixels");
}

void verifyJudgementIndicatorContinuousAverage(const RenderTarget &target) {
  Judge judge(3);
  JudgementIndicatorRenderer indicator(judge.timingWindows);
  indicator.configure(true, 0.5F, 1.0F, true, 180);
  const auto render = [&](long long now) {
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    rendering::SimpleBatchRenderer batch;
    batch.setSubmitView(rendering::ui_view);
    batch.begin();
    indicator.render(batch, now, {});
    batch.flush();
    return readPixels(target);
  };
  const auto empty = render(2'000'000);
  indicator.record(JudgeResult(Great, -60'000), 0);
  expect(render(2'000'000) == empty,
         "the indicator history disappears after its visual fade");
  expect(render(1'800'000) == empty,
         "timing history finishes its ease-in fade at exactly 1.8 seconds");
  indicator.record(JudgeResult(Great, 60'000), 2'000'000);
  const auto withOldSample = render(2'000'000);
  indicator.clear();
  indicator.record(JudgeResult(Great, 60'000), 2'000'000);
  const auto fresh = render(2'000'000);
  const auto eventPixelCount = [](const std::vector<std::uint8_t> &pixels,
                                  std::uint32_t rgb = 0xC8FFC8U) {
    size_t count = 0;
    for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
      if (pixels[i] == ((rgb >> 16) & 0xFF) &&
          pixels[i + 1] == ((rgb >> 8) & 0xFF) && pixels[i + 2] == (rgb & 0xFF)) {
        ++count;
      }
    }
    return count;
  };
  const auto normalCount = eventPixelCount(fresh);
  expect(normalCount > 0, "timing events use the judgement color without whitening");
  indicator.configure(true, 0.5F, 1.0F, true, 180, 100, 200, 100);
  const auto tallCount = eventPixelCount(render(2'000'000));
  // UI units scale by 2/3 here: allow two rasterized rows of rounding.
  expect(std::abs(static_cast<long long>(tallCount) -
                  static_cast<long long>(normalCount * 2)) <= 4,
         "event height independently doubles the timing bar");
  indicator.configure(true, 0.5F, 1.0F, true, 180, 100, 100, 300);
  expect(eventPixelCount(render(2'000'000)) == normalCount * 3,
         "event thickness independently triples the timing bar");
  indicator.configure(true, 0.5F, 1.0F, true, 180, 200, 100, 100);
  expect(render(2'000'000) != fresh &&
             eventPixelCount(render(2'000'000)) == normalCount,
         "horizontal line thickness changes without resizing timing events");
  indicator.configure(true, 0.5F, 1.0F, true, 180);

  judgement_indicator::Colorization colors;
  colors.mode = judgement_indicator::ColorizationMode::PerJudgement;
  colors.judgements[Great] = {false, 0x113355U};
  indicator.setColorization(colors);
  const auto hidden = render(2'000'000);
  expect(eventPixelCount(hidden) == 0 && hidden != empty,
         "hidden timing events retain the average pointer");
  colors.judgements[Great].visible = true;
  indicator.setColorization(colors);
  expect(eventPixelCount(render(2'000'000), 0x113355U) == normalCount,
         "per-judgement event colors reach renderer pixels");
  colors.mode = judgement_indicator::ColorizationMode::PerRange;
  colors.ranges = {{-30, 10, {true, 0xABCDEFU}}};
  indicator.setColorization(colors);
  expect(eventPixelCount(render(2'000'000)) == 0,
         "outer range hides event pixels by default");
  colors.outerRange = {true, 0x224466U};
  indicator.setColorization(colors);
  expect(eventPixelCount(render(2'000'000), 0x224466U) == normalCount,
         "fixed outer range supports custom visible event pixels");
  colors.ranges.front().toMilliseconds = 70;
  indicator.setColorization(colors);
  expect(eventPixelCount(render(2'000'000), 0xABCDEFU) == normalCount,
         "asymmetric range colors override the outer range");
  indicator.setColorization({});
  expect(render(2'000'000) == fresh, "default mode restores original pixels");

  expect(withOldSample != fresh,
         "faded samples remain in the retained bucket average");
  indicator.record(JudgeResult(Great, -60'000), 3'000'000);
  expect(render(2'000'000) == fresh,
         "future timing samples cannot move the current average");

  indicator.clear();
  indicator.record(JudgeResult(Great, 60'000), 2'000'000);
  const auto faded = render(2'900'000);
  // The pointer lies below the vertical hit markers in this centered HUD.
  const auto pointerBrightness = [&](const std::vector<std::uint8_t> &pixels) {
    int brightest = 0;
    for (unsigned y = 370; y < 380; ++y) {
      for (unsigned x = 0; x < kDrawableWidth; ++x) {
        const auto offset = (y * kDrawableWidth + x) * 4U;
        brightest = std::max(brightest,
            static_cast<int>(pixels[offset]) - empty[offset]);
      }
    }
    return brightest;
  };
  const auto markerBrightness = [&](const std::vector<std::uint8_t> &pixels) {
    int brightest = 0;
    for (unsigned y = 350; y < 354; ++y) {
      for (unsigned x = 0; x < kDrawableWidth; ++x) {
        const auto offset = (y * kDrawableWidth + x) * 4U + 1U;
        brightest = std::max(brightest,
            static_cast<int>(pixels[offset]) - empty[offset]);
      }
    }
    return brightest;
  };
  const int freshMarker = markerBrightness(fresh);
  const auto quarterFade = render(2'450'000);
  const auto threeQuarterFade = render(3'350'000);
  const int fullMarkerBrightness = 255 - empty[350 * kDrawableWidth * 4 + 1];
  expect(std::abs(freshMarker - fullMarkerBrightness) <= 1,
         "fresh timing bars render at full brightness");
  expect(std::abs(markerBrightness(quarterFade) * 16 - freshMarker * 15) <= 16 &&
             std::abs(markerBrightness(faded) * 4 - freshMarker * 3) <= 4 &&
             std::abs(markerBrightness(threeQuarterFade) * 16 - freshMarker * 7) <= 16,
         "timing bars use quadratic ease-in opacity across their 1.8-second fade");
  expect(std::abs(pointerBrightness(faded) * 4 -
                  pointerBrightness(fresh) * 3) <= 4,
         "the average pointer uses the same ease-in fade as timing bars");
  const int fadedBrightness = pointerBrightness(faded);
  indicator.record(JudgeResult(Kpoor, -150'000), 2'900'000);
  expect(pointerBrightness(render(2'900'000)) == fadedBrightness,
         "an empty hit does not refresh the average pointer");

  const auto pointerX = [&](const std::vector<std::uint8_t> &pixels) {
    int left = kDrawableWidth;
    int right = -1;
    for (unsigned y = 370; y < 380; ++y) {
      for (unsigned x = 0; x < kDrawableWidth; ++x) {
        const auto offset = (y * kDrawableWidth + x) * 4U;
        if (static_cast<int>(pixels[offset]) - empty[offset] > 20) {
          left = std::min(left, static_cast<int>(x));
          right = std::max(right, static_cast<int>(x));
        }
      }
    }
    return right < 0 ? -1 : (left + right) / 2;
  };
  indicator.clear();
  indicator.record(JudgeResult(Great, -60'000), 3'000'000);
  indicator.record(JudgeResult(Great, 60'000), 2'000'000);
  expect(render(2'000'000) == fresh,
         "a past sample arriving after a future sample still supplies its average");

  indicator.clear();
  indicator.record(JudgeResult(Great, -60'000), 0);
  indicator.record(JudgeResult(Great, 60'000), 1'000'000);
  const int beforeExpiry = pointerX(render(1'799'999));
  expect(beforeExpiry >= 0 && pointerX(render(1'800'000)) == beforeExpiry,
         "the average does not move when an older hit bar fades out");

  indicator.clear();
  indicator.record(JudgeResult(Great, 30'000), 3'600'000);
  const int weightedTimingX = pointerX(render(3'600'000));
  indicator.clear();
  for (int index = 0; index < 96; ++index) {
    indicator.record(JudgeResult(Great, index < 32 ? -70'000 :
                                       index < 64 ? 0 : 70'000),
                     (index / 32) * 1'800'000LL);
  }
  // Equal-sized groups one half-life apart have weights 1:2:4: +30 ms.
  expect(weightedTimingX >= 0 &&
             pointerX(render(3'600'000)) == weightedTimingX,
         "continuous weighting halves older input weight every 1.8 seconds");
  indicator.clear();
  indicator.record(JudgeResult(PGreat, 0), 2'000'000);
  const int zeroTimingX = pointerX(render(2'000'000));
  judgement_indicator::TimingAverageHistory prefix;
  prefix.add(-60'000, 2'000'000);
  indicator.clear(prefix);
  indicator.record(JudgeResult(Great, -60'000), 3'000'000);
  indicator.record(JudgeResult(Great, 60'000), 2'000'000);
  expect(pointerX(render(2'000'000)) == zeroTimingX,
         "eligible retained inputs combine with the older prefix despite future arrivals");
  prefix = {};
  prefix.add(-60'000, 3'000'000);
  indicator.clear(prefix);
  indicator.record(JudgeResult(Great, 60'000), 2'000'000);
  expect(render(2'000'000) == fresh,
         "a future summarized prefix does not hide eligible retained timing");
  indicator.clear();
  for (int index = 0; index < 192; ++index) {
    indicator.record(JudgeResult(Great, index < 96 ? -60'000 : 60'000),
                     2'000'000);
  }
  expect(pointerX(render(2'000'000)) == zeroTimingX,
         "simultaneous inputs keep equal weight even after the bar bucket wraps");

  indicator.clear();
  for (int index = 0; index < 96; ++index) {
    indicator.record(JudgeResult(Great, -60'000), 2'000'000);
  }
  indicator.record(JudgeResult(Great, -60'000), 3'000'000);
  for (int index = 0; index < 96; ++index) {
    indicator.record(JudgeResult(Great, 60'000), 2'000'000);
  }
  expect(pointerX(render(2'000'000)) == zeroTimingX,
         "a mixed-time evicted prefix preserves past inputs while excluding future inputs");

}

void verifySelectedSkinTimingPointerStaysOnScreen(const RenderTarget &target) {
  Judge judge(3);
  JudgementIndicatorRenderer indicator(judge.timingWindows);
  const auto render = [&](float y, float judgeY) {
    indicator.configure(true, y, 1.0F, false, 180);
    indicator.clear();
    indicator.record(JudgeResult(Great, 60'000), 1'000'000);
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    rendering::SimpleBatchRenderer batch;
    batch.setSubmitView(rendering::ui_view);
    batch.begin();
    indicator.render(batch, 1'000'000,
        {.judgeY = judgeY, .upperBound = 0,
         .playAreaLeftX = 500, .playAreaWidth = 280,
         .noteRenderWidth = 40, .noteRenderHeight = 20,
         .verticalDirection = -1.0F, .hudModeOverride = false});
    batch.flush();
    const auto pixels = readPixels(target);
    int pointerPixels = 0;
    for (std::size_t offset = 0; offset < pixels.size(); offset += 4) {
      if (pixels[offset] > 220 && pixels[offset + 1] > 180 &&
          pixels[offset + 2] < 150) ++pointerPixels;
    }
    return pointerPixels;
  };
  configureGeometryAndViews(target.framebuffer);
  const float bottom = static_cast<float>(rendering::window_height);
  const int centered = render(0.5F, bottom);
  expect(centered > 0 && render(0.0F, bottom) == centered &&
             render(0.0F, bottom - 1.0F) == centered &&
             render(1.0F, bottom) == centered,
         "selected-skin average pointer stays fully visible at both screen edges");
}

void verifyCapturedFrameRetainsContinuousAverage(const RenderTarget &target) {
  const auto render = [&](bool wrappedHistory, bool mixedTimePrefix = false) {
    PresentationStateFixture fixture;
    auto configuration = presentationConfig(kAfterCoverPercent);
    configuration.judgementIndicatorHudMode = true;
    configuration.judgementIndicatorY = 0.5F;
    fixture.store.setConfiguration(configuration);
    for (int index = 0; index < (wrappedHistory ? 192 : 1); ++index) {
      if (mixedTimePrefix && index == 96) {
        fixture.store.onTimingSample(JudgeResult(Great, -60'000),
            {.visualTimeMicros = kPastInvisibleRenderMicros + 1'000'000});
      }
      fixture.store.onTimingSample(
          JudgeResult(Great, wrappedHistory ? (index < 96 ? -60'000 : 60'000) : 0),
          {.visualTimeMicros = kPastInvisibleRenderMicros});
    }
    const auto frame = fixture.input(71);
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    rendering::UiBatchRenderer batch;
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      fixture.renderer.render(context, frame.state, frame.projection);
    }
    const auto pixels = readPixels(target);
    // The HUD pointer occupies these rows below the independently drawn bars.
    return std::vector<std::uint8_t>(
        pixels.begin() + 370 * kDrawableWidth * 4,
        pixels.begin() + 380 * kDrawableWidth * 4);
  };
  expect(render(true) == render(false),
         "captured frames retain the continuous average beyond 96 visible bars");
  expect(render(true, true) == render(false),
         "captured frames filter mixed-time prefixes after the visible bars wrap");
}

void verifyPreparedFrameRetainsRecentJudgementIndicatorSamples() {
  PresentationStateFixture fixture;
  PlayfieldPresentationEventFanout fanout(fixture.store, fixture.renderer);
  for (const auto &[judgement, diffMicros, visualMicros] :
       std::array<std::tuple<Judgement, long long, long long>, 3>{
           {{PGreat, -1'500, 1'400'000},
            {Great, 500, 1'401'000},
            {Good, 2'000, 1'402'000}}}) {
    fanout.onJudge(JudgeResult(judgement, diffMicros), 1, 2,
                   {.songTimeMicros = visualMicros,
                    .visualTimeMicros = visualMicros,
                    .bgaTimeMicros = visualMicros},
                   true);
  }

  const PresentationInput frame = fixture.input(71);
  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) ==
             PresentationFrameOutcome::Ready,
         "the multi-judge built-in frame prepares successfully");
  expect(fixture.renderer.judgementIndicatorSampleCountForTesting() == 3,
         "preparing a captured frame retains every recent judgement sample");
}

void verifyTimingOnlySampleDoesNotBecomeAHudJudgement() {
  PresentationStateFixture fixture;
  PlayfieldPresentationEventFanout fanout(fixture.store, fixture.renderer);
  fanout.onTimingSample(JudgeResult(Great, -25'000),
                        {.songTimeMicros = 1'400'000,
                         .visualTimeMicros = 1'390'000,
                         .bgaTimeMicros = 1'380'000});
  expect(fixture.renderer.judgementIndicatorSampleCountForTesting() == 1 &&
             fixture.renderer.pendingJudgementForTesting().judgement == None,
         "timing-only input reaches the renderer without changing HUD text");
  const auto frame = fixture.input(72);
  expect(frame.state.judgementIndicatorSampleCount == 1 &&
             frame.state.lastJudge.judgement == None,
         "captured timing-only input does not create a scoring judgement");
  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) ==
             PresentationFrameOutcome::Ready &&
             fixture.renderer.judgementIndicatorSampleCountForTesting() == 1 &&
             fixture.renderer.pendingJudgementForTesting().judgement == None,
         "restoring timing history cannot turn an LN head into HUD feedback");
}

void verifyPreparedFrameKeepsTheLatestNonSampledJudgementForHudText() {
  PresentationStateFixture fixture;
  PlayfieldPresentationEventFanout fanout(fixture.store, fixture.renderer);
  fanout.onJudge(JudgeResult(Great, -1'500), 1, 2,
                 {.songTimeMicros = 1'400'000,
                  .visualTimeMicros = 1'400'000,
                  .bgaTimeMicros = 1'400'000},
                 true);
  fanout.onJudge(JudgeResult(Kpoor, 3'000), 0, 2,
                 {.songTimeMicros = 1'401'000,
                  .visualTimeMicros = 1'401'000,
                  .bgaTimeMicros = 1'401'000},
                 false);

  const PresentationInput frame = fixture.input(72);
  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) ==
             PresentationFrameOutcome::Ready,
         "a frame with sampled and non-sampled judgements prepares");
  expect(fixture.renderer.pendingJudgementForTesting().judgement == Kpoor &&
             fixture.renderer.pendingJudgementForTesting().Diff == 3'000,
         "indicator reconstruction leaves HUD text on the latest non-sampled "
         "judgement");
}

void verifyPreparedFrameUsesSavedBestGhostForBuiltInBestPacemaker() {
  PresentationStateFixture fixture;
  PresentationInput frame = fixture.input(73);
  frame.state.authority.pacemakerTarget = {.enabled = true,
                                           .label = "BEST",
                                           .finalScore = 3,
                                           .maxScore = 4,
                                           .totalNotes = 2};
  frame.state.authority.pacemakerStatus = {.enabled = true,
                                           .label = "BEST",
                                           .currentScore = 2,
                                           .targetScore = 1,
                                           .finalTargetScore = 3,
                                           .maxScore = 4,
                                           .delta = 1,
                                           .playedNotes = 1,
                                           .totalNotes = 2};
  frame.state.authority.bestScoreTarget = {
      .enabled = true,
      .label = "BEST",
      .finalScore = 3,
      .maxScore = 4,
      .totalNotes = 2,
      .usesReplayProgression = true,
      .scoreAfterNotes = pacemaker::ScoreProgression({0, 2, 3}),
  };

  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) ==
             PresentationFrameOutcome::Ready,
         "a built-in BEST ghost frame prepares successfully");
  const auto pacemaker = fixture.renderer.pacemakerStateForTesting();
  expect(pacemaker.usesReplayProgression && pacemaker.targetScore == 2 &&
             pacemaker.delta == 0,
         "built-in BEST pacemaker uses the saved-best ghost progression");
  frame.state.configuration.pacemakerDisplayMode = ::pacemaker::DisplayMode::ScoreMinus;
  frame.projection.frameSerial = ++frame.state.clock.serial;
  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) == PresentationFrameOutcome::Ready,
         "Score minus frame prepares");
  expect(fixture.renderer.pacemakerStateForTesting().delta == 1,
         "Score minus uses maximum final score rather than BEST ghost pace");
  frame.state.configuration.pacemakerDisplayMode = ::pacemaker::DisplayMode::ScorePlus;
  frame.projection.frameSerial = ++frame.state.clock.serial;
  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) == PresentationFrameOutcome::Ready,
         "Score plus frame prepares");
  expect(fixture.renderer.pacemakerStateForTesting().delta == -1,
         "Score plus compares current EX directly with final BEST");
}

void verifyPreparedFrameKeepsLinearBestPacemakerWithoutSavedGhost() {
  PresentationStateFixture fixture;
  PresentationInput frame = fixture.input(74);
  frame.state.authority.pacemakerTarget = {.enabled = true,
                                           .label = "BEST",
                                           .finalScore = 3,
                                           .maxScore = 4,
                                           .totalNotes = 2};
  frame.state.authority.pacemakerStatus = {.enabled = true,
                                           .label = "BEST",
                                           .currentScore = 2,
                                           .targetScore = 1,
                                           .finalTargetScore = 3,
                                           .maxScore = 4,
                                           .delta = 1,
                                           .playedNotes = 1,
                                           .totalNotes = 2};
  frame.state.authority.bestScoreTarget = {.enabled = true,
                                           .label = "BEST",
                                           .finalScore = 3,
                                           .maxScore = 4,
                                           .totalNotes = 2};

  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) ==
             PresentationFrameOutcome::Ready,
         "a built-in BEST fallback frame prepares successfully");
  const auto pacemaker = fixture.renderer.pacemakerStateForTesting();
  expect(!pacemaker.usesReplayProgression && pacemaker.targetScore == 1 &&
             pacemaker.delta == 1,
         "built-in BEST pacemaker remains linear without a saved-best ghost");
}

void verifyPreparedFrameKeepsPacemakerOffWithSavedBestGhost() {
  PresentationStateFixture fixture;
  PresentationInput frame = fixture.input(75);
  frame.state.authority.pacemakerTarget = {};
  frame.state.authority.pacemakerStatus = {};
  frame.state.authority.bestScoreTarget = {
      .enabled = true,
      .label = "BEST",
      .finalScore = 3,
      .maxScore = 4,
      .totalNotes = 2,
      .usesReplayProgression = true,
      .scoreAfterNotes = pacemaker::ScoreProgression({0, 2, 3}),
  };

  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) ==
             PresentationFrameOutcome::Ready,
         "a built-in Pacemaker-off frame prepares successfully");
  const auto pacemaker = fixture.renderer.pacemakerStateForTesting();
  expect(!pacemaker.enabled && !pacemaker.usesReplayProgression,
         "built-in Pacemaker remains off despite a saved-best ghost");
}

void verifyPreparedPresentationIsOneShot(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  bgfx::touch(rendering::clear_view);

  PresentationStateFixture fixture;
  const PresentationInput frame = fixture.input(11);
  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) ==
             PresentationFrameOutcome::Ready,
         "a matched nonzero built-in frame prepares successfully");

  RenderContext context;
  const PresentationFrameResult first = fixture.renderer.render(context);
  expect(first.frameSerial == 11 &&
             first.outcome == PresentationFrameOutcome::Ready &&
             first.submittedMode == PresentationMode::BuiltIn &&
             first.bgaCompositeMode ==
                 GameplayBgaCompositeMode::FullscreenBuiltIn &&
             !first.failure.has_value(),
         "the first result render submits the exact prepared built-in frame");
  const std::size_t submittedFrameCount = fixture.recorder.frames.size();

  const PresentationFrameResult second = fixture.renderer.render(context);
  expect(second.frameSerial == 0 &&
             second.outcome == PresentationFrameOutcome::CriticalFailure &&
             second.failure.has_value() &&
             second.failure->diagnostic.code ==
                 "presentation.frame_not_prepared" &&
             fixture.recorder.frames.size() == submittedFrameCount,
         "result rendering consumes its prepared frame and cannot submit it twice");
  const auto failure = fixture.renderer.lastFailure();
  expect(failure.has_value() &&
             failure->diagnostic.code == "presentation.frame_not_prepared",
         "the consumed-frame failure is retained by lastFailure");
  bgfx::frame();
}

void verifyRenderDoesNotRewindPreparedTraversal(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  bgfx::touch(rendering::clear_view);

  PresentationStateFixture fixture;
  const PresentationInput initial = fixture.input(61);
  PresentationInput regressive = fixture.input(62);
  regressive.projection.builtInPlan.traversedTimelineOrdinals = {0};
  regressive.projection.builtInPlan.nextStartRetainedOrdinal = 0;

  expect(fixture.renderer.prepareFrame(initial.state, initial.projection) ==
             PresentationFrameOutcome::Ready,
         "the initial serial advances the retained traversal cursor");
  const std::uint32_t advancedCursor =
      fixture.renderer.projectionTraversal().startRetainedOrdinal;
  expect(advancedCursor > 0,
         "the initial prepared frame moves the retained traversal forward");

  expect(fixture.renderer.prepareFrame(regressive.state, regressive.projection) ==
             PresentationFrameOutcome::Ready,
         "a newer serial accepts a projection captured before the advance");

  RenderContext context;
  const PresentationFrameResult result = fixture.renderer.render(context);
  expect(result.frameSerial == 62 &&
             result.outcome == PresentationFrameOutcome::Ready &&
             fixture.renderer.projectionTraversal().startRetainedOrdinal ==
                 advancedCursor,
         "rendering a regressive prepared plan keeps traversal forward and "
         "returns its one-shot ready result");
  bgfx::frame();
}

void verifySerialOrderingAndReset() {
  PresentationStateFixture fixture;
  const PresentationInput newest = fixture.input(31);
  const auto order = fixture.renderer.projectionTraversal().playableLaneOrder;
  expect(order && *order == std::vector<int>({0, 2, 4, 6, 1, 3, 5, 7}) &&
             newest.projection.builtInTraversal &&
             newest.projection.builtInTraversal->playableLaneOrder == order,
         "frame snapshots share the renderer's white, blue, scratch lane order");
  std::size_t traversalAllocations = 0;
  {
    test_support::AllocationSizeObserver allocations;
    for (int i = 0; i < 100; ++i) (void)fixture.renderer.projectionTraversal();
    traversalAllocations = allocations.count();
  }
  expect(traversalAllocations == 0, "capturing lane order must not allocate per frame");
  expect(fixture.renderer.prepareFrame(newest.state, newest.projection) ==
             PresentationFrameOutcome::Ready,
         "the first serial in an epoch prepares successfully");
  const std::uint32_t advancedCursor =
      fixture.renderer.projectionTraversal().startRetainedOrdinal;
  expect(advancedCursor > 0,
         "successful prepare advances the retained Beatoraja traversal cursor");

  expect(fixture.renderer.prepareFrame(newest.state, newest.projection) ==
             PresentationFrameOutcome::CriticalFailure,
         "an exact duplicate frame serial is rejected");
  const auto duplicateFailure = fixture.renderer.lastFailure();
  expect(duplicateFailure.has_value() &&
             duplicateFailure->frameSerial == 31 &&
             duplicateFailure->diagnostic.code ==
                 "presentation.frame_duplicate" &&
             fixture.renderer.projectionTraversal().startRetainedOrdinal ==
                 advancedCursor,
         "duplicate rejection identifies the serial and preserves traversal");

  PresentationInput stale = newest;
  stale.state.clock.serial = 30;
  stale.projection.frameSerial = 30;
  stale.projection.builtInPlan.traversedTimelineOrdinals = {0};
  stale.projection.builtInPlan.nextStartRetainedOrdinal = 0;
  expect(fixture.renderer.prepareFrame(stale.state, stale.projection) ==
             PresentationFrameOutcome::CriticalFailure,
         "an out-of-order frame serial is rejected");
  const auto staleFailure = fixture.renderer.lastFailure();
  expect(staleFailure.has_value() && staleFailure->frameSerial == 30 &&
             staleFailure->diagnostic.code == "presentation.frame_stale" &&
             fixture.renderer.projectionTraversal().startRetainedOrdinal ==
                 advancedCursor,
         "stale rejection cannot rewind the retained traversal cursor");

  fixture.renderer.reset();
  expect(fixture.renderer.projectionTraversal().startRetainedOrdinal == 0 &&
             fixture.renderer.projectionTraversal().playableLaneOrder == order &&
             !fixture.renderer.lastFailure().has_value(),
         "reset clears traversal and presentation failure state");
  const PresentationInput reopened = fixture.input(31);
  expect(fixture.renderer.prepareFrame(reopened.state, reopened.projection) ==
             PresentationFrameOutcome::Ready,
         "reset opens a new serial epoch that may reuse the prior serial");
}

void verifyPrepareFailurePrecedesSubmission() {
  PresentationStateFixture fixture;
  PresentationInput mismatch = fixture.input(41);
  mismatch.projection.frameSerial = 42;
  expect(fixture.renderer.prepareFrame(mismatch.state, mismatch.projection) ==
             PresentationFrameOutcome::CriticalFailure,
         "a state/projection serial mismatch fails during prepare");
  expect(fixture.recorder.frames.empty() &&
             fixture.recorder.submissions.empty(),
         "prepare failure occurs before any built-in GPU submission path");

  RenderContext context;
  const PresentationFrameResult result = fixture.renderer.render(context);
  expect(result.frameSerial == 41 &&
             result.outcome == PresentationFrameOutcome::CriticalFailure &&
             result.failure.has_value() &&
             result.failure->frameSerial == result.frameSerial &&
             result.failure->diagnostic.code ==
                 "presentation.frame_mismatch" &&
             fixture.recorder.frames.empty() &&
             fixture.recorder.submissions.empty(),
         "a pre-submit prepare failure returns the exact failed serial "
         "without drawing");

  const PresentationFrameResult consumed = fixture.renderer.render(context);
  expect(consumed.frameSerial == 0 && consumed.failure.has_value() &&
             consumed.failure->diagnostic.code ==
                 "presentation.frame_not_prepared" &&
             fixture.recorder.frames.empty() &&
             fixture.recorder.submissions.empty(),
         "even a failed prepared transaction is consumed exactly once");
}

void verifySubmissionFailurePropagatesAfterConsumption() {
  PresentationStateFixture fixture;
  SubmissionPhaseThrowingRecorder recorder;
  fixture.renderer.setCharacterizationRecorder(&recorder);
  const PresentationInput frame = fixture.input(51);
  expect(fixture.renderer.prepareFrame(frame.state, frame.projection) ==
             PresentationFrameOutcome::Ready,
         "the submission-exception fixture prepares before drawing");

  RenderContext context;
  bool propagated = false;
  std::optional<PresentationFrameResult> fabricatedFailureResult;
  try {
    fabricatedFailureResult = fixture.renderer.render(context);
  } catch (const std::runtime_error &error) {
    propagated =
        std::string_view(error.what()) ==
        "submission-phase characterization failure";
  }
  expect(recorder.reachedLaneBeamPass && propagated &&
             !fabricatedFailureResult.has_value(),
         "a submission-phase exception propagates instead of reporting an "
         "atomic recoverable frame failure");

  const PresentationFrameResult consumed = fixture.renderer.render(context);
  expect(consumed.frameSerial == 0 && consumed.failure.has_value() &&
             consumed.failure->diagnostic.code ==
                 "presentation.frame_not_prepared",
         "a throwing submission path still consumes the prepared transaction");
  bgfx::frame();
}

void verifyFactoryUsesBorrowedNonNullChart() {
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  std::unique_ptr<BuiltInPlayfieldPresentation> presentation =
      createBuiltInPlayfieldPresentation({
          .chart = *fixture.chart,
          .timingWindows = judge.timingWindows,
          .visibleTimeDurationMilliseconds =
              presentationConfig(kAfterCoverPercent)
                  .visibleTimeDurationMilliseconds,
          .renderHud = false,
          .playbackRate = {},
      });
  expect(presentation != nullptr &&
             presentation->activeMode() == PresentationMode::BuiltIn &&
             presentation->projectionLatePoorTimingMicros() > 0,
         "the factory constructs a concrete built-in presentation from a "
         "non-null chart reference");

  presentation.reset();
  expect(fixture.chart->Meta.Title == "Synthetic Built-in 7K",
         "the caller-owned chart remains alive after the borrowed "
         "presentation is destroyed first");
}

void verifyBuiltInTimingWindowsFollowPracticeJudgePlan() {
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 667, false);
  auto changedWindows = judge.timingWindows;
  changedWindows[Bad] = {-345'000, 456'000};

  renderer.updateJudgeTimingWindows(changedWindows);

  expect(renderer.projectionLatePoorTimingMicros() == 456'000 &&
             renderer.judgementIndicatorTimingWindowForTesting(Bad) ==
                 changedWindows[Bad],
         "retained practice judge plan updates built-in projection and "
         "indicator windows together");
}

void verifyTerminalZeroNoteRowsAdvanceLegacyScroll(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  bgfx::touch(rendering::clear_view);

  bms_parser::Chart chart;
  chart.Meta.Bpm = 120.0;
  chart.Meta.MinBpm = 120.0;
  chart.Meta.MaxBpm = 120.0;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure();
  chart.Measures.push_back(measure);
  const auto addTimeline = [measure](long long timeMicros, double beat) {
    auto *timeline = new bms_parser::TimeLine(8, false);
    timeline->Timing = timeMicros;
    timeline->BeatPosition = beat;
    timeline->Bpm = 120.0;
    measure->TimeLines.push_back(timeline);
    return timeline;
  };
  auto *measureStart = addTimeline(0, 0.0);
  measureStart->IsFirstInMeasure = true;
  auto *lastNote = addTimeline(1'000'000, 1.0);
  lastNote->SetNote(0, new bms_parser::Note(bms_parser::Parser::NoWav));
  // These real parser rows deliberately carry no note or scroll change.
  addTimeline(1'500'000, 1.5);
  addTimeline(2'000'000, 2.0);

  Judge judge(chart.Meta.Rank);
  BMSRenderer renderer(&chart, judge.timingWindows, 1'500, true);
  Recorder recorder;
  renderer.setCharacterizationRecorder(&recorder);
  RenderContext context;
  renderer.render(context, 1'250'000, 1'250'000);

  expect(!recorder.frames.empty() &&
             std::abs(recorder.frames.back().currentScrollPosition - 1.25) <
                 0.0001,
         "terminal zero-note rows keep legacy built-in scroll moving after "
         "the final note");
  bgfx::frame();
}

void verifyFinalMeasureTailAdvancesLegacyScroll(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  bgfx::touch(rendering::clear_view);

  bms_parser::Chart chart;
  chart.Meta.Bpm = 120.0;
  chart.Meta.MinBpm = 120.0;
  chart.Meta.MaxBpm = 120.0;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalLength = 2'000'000;
  auto *measure = new bms_parser::Measure();
  measure->Scale = 1.0;
  chart.Measures.push_back(measure);
  const auto addTimeline = [measure](long long timeMicros, double beat) {
    auto *timeline = new bms_parser::TimeLine(8, false);
    timeline->Timing = timeMicros;
    timeline->BeatPosition = beat;
    timeline->Bpm = 120.0;
    measure->TimeLines.push_back(timeline);
    return timeline;
  };
  auto *measureStart = addTimeline(0, 0.0);
  measureStart->IsFirstInMeasure = true;
  auto *lastPlayable = addTimeline(1'000'000, 0.5);
  lastPlayable->SetNote(0, new bms_parser::Note(bms_parser::Parser::NoWav));
  addTimeline(1'750'000, 0.875);

  Judge judge(chart.Meta.Rank);
  BMSRenderer renderer(&chart, judge.timingWindows, 1'500, true);
  Recorder recorder;
  renderer.setCharacterizationRecorder(&recorder);
  RenderContext context;
  renderer.render(context, 1'900'000, 1'900'000);

  expect(!recorder.frames.empty() &&
             std::abs(recorder.frames.back().currentScrollPosition - 0.95) <
                 0.0001,
         "final measure tail keeps legacy built-in scroll moving after the "
         "last parser timeline");
  bgfx::frame();
}

Json configurationJson(const PlayfieldPresentationConfig &config) {
  return {
      {"visibleTimeDurationMilliseconds",
       config.visibleTimeDurationMilliseconds},
      {"visibleTimeUseMilliseconds", config.visibleTimeUseMilliseconds},
      {"hispeedFixMode", static_cast<int>(config.hispeedFixMode)},
      {"playAreaWidth", canonical(config.playAreaWidth)},
      {"laneBeamsEnabled", config.laneBeamsEnabled},
      {"laneCoverHispeedFactor", canonical(config.laneCoverHispeedFactor)},
      {"laneBeamLengthPercent", config.laneBeamLengthPercent},
      {"noteStartPositionPercent", config.noteStartPositionPercent},
      {"laneBeamClockUsesRenderTime", config.laneBeamClockUsesRenderTime},
      {"showInvisibleNotes", config.showInvisibleNotes},
      {"judgementIndicatorEnabled", config.judgementIndicatorEnabled},
      {"judgementIndicatorY", canonical(config.judgementIndicatorY)},
      {"judgementIndicatorWidthScale",
       canonical(config.judgementIndicatorWidthScale)},
      {"judgementIndicatorHudMode", config.judgementIndicatorHudMode},
      {"judgementIndicatorRangeMilliseconds",
       config.judgementIndicatorRangeMilliseconds},
      {"judgementTextY", canonical(config.judgementTextY)},
      {"judgementTimingY", canonical(config.judgementTimingY)},
      {"judgementTextSizePercent", config.judgementTextSizePercent},
      {"judgementTextBold", config.judgementTextBold},
      {"judgementTimingSizePercent", config.judgementTimingSizePercent},
      {"judgementTimingBold", config.judgementTimingBold},
      {"pacemakerDiffY", canonical(config.pacemakerDiffY)},
      {"pacemakerDiffSizePercent", config.pacemakerDiffSizePercent},
      {"pacemakerDiffBold", config.pacemakerDiffBold},
      {"judgementCounterEnabled", config.judgementCounterEnabled},
      {"judgementCounterPosition",
       static_cast<int>(config.judgementCounterPosition)},
      {"fastSlowCriteria", static_cast<int>(config.fastSlowCriteria)},
      {"millisecondsCriteria", static_cast<int>(config.millisecondsCriteria)},
      {"gaugeBarPosition", static_cast<int>(config.gaugeBarPosition)},
      {"touchVisualizationEnabled", config.touchVisualizationEnabled},
      {"replayGhostRenderingEnabled", config.replayGhostRenderingEnabled},
  };
}

Json inputEventsJson() {
  return Json::array({
      {{"sequence", 0},
       {"kind", "lanePress"},
       {"lane", 4},
       {"eventTimeMicros", 1'575'000},
       {"judge", "pgreat"},
       {"diffMicros", -250}},
      {{"sequence", 1},
       {"kind", "laneRelease"},
       {"lane", 4},
       {"eventTimeMicros", 1'600'000}},
      {{"sequence", 2},
       {"kind", "judge"},
       {"judge", "great"},
       {"diffMicros", 1'500},
       {"combo", 24},
       {"score", 123456},
       {"recordTimingSample", true},
       {"clock",
        {{"songTimeMicros", kGameplayMicros},
         {"visualTimeMicros", kRenderMicros},
         {"bgaTimeMicros", kBgaMicros}}}},
      {{"sequence", 3},
       {"kind", "touchDown"},
       {"fingerId", 42},
       {"songTimeMicros", 1'600'000},
       {"normalized", {0.33, 0.72}}},
  });
}

Json hudJson(const PlayfieldVisualState &state) {
  Json counters = Json::object();
  for (const auto judgement : {PGreat, Great, Good, Bad, Poor, Kpoor}) {
    const auto found = state.authority.judgementCounters.find(judgement);
    counters[judgementName(judgement)] =
        found == state.authority.judgementCounters.end() ? 0 : found->second;
  }
  return {
      {"lastJudge", judgementName(state.lastJudge.judgement)},
      {"lastJudgeVisualMicros", state.lastJudgeVisualMicros},
      {"combo", state.combo},
      {"score", state.score},
      {"fastSlowMicros", state.fastSlowMicros},
      {"judgementCounters", std::move(counters)},
      {"comboBreak", state.authority.comboBreak},
      {"gauge",
       {{"type", static_cast<int>(state.authority.gaugeType)},
        {"autoShift", static_cast<int>(state.authority.gaugeAutoShift)},
        {"value", canonical(state.authority.currentGauge)},
        {"maximum",
         canonical(state.authority
                       .gaugeRules
                       .gauges[gaugeTypeIndex(state.authority.gaugeType)]
                       .maximum)}}},
      {"pacemaker",
       {{"enabled", state.authority.pacemakerStatus.enabled},
        {"label", state.authority.pacemakerStatus.label},
        {"currentScore", state.authority.pacemakerStatus.currentScore},
        {"targetScore", state.authority.pacemakerStatus.targetScore},
        {"delta", state.authority.pacemakerStatus.delta},
        {"playedNotes", state.authority.pacemakerStatus.playedNotes}}},
      {"playOptionLabel", state.authority.playOptionLabel},
      {"autoPlayMarkVisible", state.authority.autoPlayMarkVisible},
  };
}

Json touchBoundsJson(const ScenarioResult &scenario) {
  Json uiQuad = Json::array();
  Json normalizedQuad = Json::array();
  if (scenario.hasTouchBounds) {
    for (const auto &[x, y] : scenario.touchBounds) {
      uiQuad.push_back({canonical(x), canonical(y)});
      normalizedQuad.push_back(
          {canonical(x / rendering::window_width),
           canonical(y / rendering::window_height)});
    }
  }
  return {
      {"order", {"bottomLeft", "bottomRight", "topLeft", "topRight"}},
      {"uiQuad", std::move(uiQuad)},
      {"normalizedQuad", std::move(normalizedQuad)},
      {"lanes", {7, 0, 1, 2, 3, 4, 5, 6}},
      {"scratch", {true, false, false, false, false, false, false, false}},
  };
}

void canonicalizeNoteSubmissionOrder(Json &submissions) {
  // The main view uses bgfx::ViewMode::DepthAscending. Long-note lookahead
  // collection uses pointer-keyed unordered storage, so CPU recording order
  // between distinct depths is not render order. Preserve equal-depth order
  // and every nontexture pass boundary while comparing texture-note runs.
  const auto isTextureNote = [](const Json &entry) {
    const auto &kind = entry.at("kind");
    return entry.at("view") == "main" &&
           (kind == "normal" || kind == "mine" || kind == "longBody" ||
            kind == "longTail" || kind == "longHead");
  };
  auto begin = submissions.begin();
  while (begin != submissions.end()) {
    begin = std::find_if(begin, submissions.end(), isTextureNote);
    const auto end = std::find_if_not(begin, submissions.end(), isTextureNote);
    std::stable_sort(begin, end, [](const Json &left, const Json &right) {
      return left.at("depth").get<std::uint32_t>() <
             right.at("depth").get<std::uint32_t>();
    });
    begin = end;
  }
  for (std::size_t index = 0; index < submissions.size(); ++index) {
    submissions[index]["sequence"] = index;
  }
}

Json scenarioJson(const ScenarioResult &scenario) {
  expect(scenario.recorder.frames.size() == 1,
         "each independent characterization scenario records one frame");
  if (scenario.recorder.frames.empty()) {
    return Json::object();
  }
  const auto &frame = scenario.recorder.frames.front();
  Json projections = Json::array();
  for (std::size_t sequence = 0;
       sequence < scenario.recorder.projections.size(); ++sequence) {
    const auto &projection = scenario.recorder.projections[sequence];
    projections.push_back({
        {"sequence", sequence},
        {"timelineOrdinal", projection.timelineOrdinal},
        {"timeMicros", projection.timelineMicros},
        {"y", canonical(projection.y)},
        {"future", projection.future},
        {"finite", projection.finite},
    });
  }

  Json submissions = Json::array();
  for (std::size_t sequence = 0;
       sequence < scenario.recorder.submissions.size(); ++sequence) {
    const auto &submission = scenario.recorder.submissions[sequence];
    // The v1 golden records HUD passes; accent geometry is checked separately.
    if (submission.kind == characterization::SubmissionKind::JudgementAccentBar)
      continue;
    Json item = {
        {"sequence", submissions.size()},
        {"kind", submissionKindName(submission.kind)},
        {"view", surfaceName(submission.surface)},
        {"depth", submission.depth},
        {"timelineOrdinal", submission.timelineOrdinal},
        {"pairedTimelineOrdinal", submission.pairedTimelineOrdinal},
        {"timeMicros", submission.timelineMicros},
        {"lane", submission.lane},
        {"primitiveOrdinal", submission.primitiveOrdinal},
        {"longBodyState", longBodyStateName(submission.longBodyState)},
        {"rect",
         {canonical(submission.rect.x), canonical(submission.rect.y),
          canonical(submission.rect.width),
          canonical(submission.rect.height)}},
    };
    submissions.push_back(std::move(item));
  }

  canonicalizeNoteSubmissionOrder(submissions);
  return {
      {"name", scenario.coverPercent == kBeforeCoverPercent ? "cover0"
                                                            : "cover24"},
      {"frameSerial", scenario.state.clock.serial},
      {"clock",
       {{"visualTimeMicros", scenario.state.clock.visualTimeMicros},
        {"gameplayTimeMicros", scenario.state.clock.gameplayTimeMicros},
        {"replayTouchTimeMicros",
         scenario.state.clock.replayTouchTimeMicros},
        {"bgaTimeMicros", scenario.state.clock.bgaTimeMicros}}},
      {"projectionBounds",
       {{"currentScrollPosition", canonical(frame.currentScrollPosition)},
        {"visibleScrollMin", canonical(frame.visibleScrollMinimum)},
        {"visibleScrollMax", canonical(frame.visibleScrollMaximum)},
        {"visibleReferenceBpm", canonical(frame.visibleReferenceBpm)},
        {"hispeed", canonical(frame.hispeed)},
        {"rxhs", canonical(frame.rxhs)},
        {"playAreaLeftX", canonical(frame.playAreaLeftX)},
        {"playAreaWidth", canonical(frame.playAreaWidth)},
        {"noteWidth", canonical(frame.noteRenderWidth)},
        {"noteHeight", canonical(frame.noteRenderHeight)},
        {"lowerY", canonical(frame.lowerBound)},
        {"judgeY", canonical(frame.judgeY)},
        {"upperY", canonical(frame.upperBound)},
        {"noteVisibleUpperY", canonical(frame.noteVisibleUpperBound)}}},
      {"timelineProjection", std::move(projections)},
      {"submissions", std::move(submissions)},
      {"hud", hudJson(scenario.state)},
      {"touchBounds", touchBoundsJson(scenario)},
  };
}

void verifyNoteTraceComparisonPreservesRenderSemantics(const ScenarioResult &scenario) {
  const Json original = scenarioJson(scenario).at("submissions");
  const auto indexOf = [&](std::string_view kind, int lane) {
    const auto found = std::ranges::find_if(original, [&](const auto &entry) {
      return entry.at("kind") == kind && entry.at("lane") == lane;
    });
    expect(found != original.end(), "the real trace contains the note-order probe");
    return static_cast<std::size_t>(std::distance(original.begin(), found));
  };
  const auto body4 = indexOf("longBody", 4);
  const auto body6 = indexOf("longBody", 6);
  const auto tail4 = indexOf("longTail", 4);
  const auto head4 = indexOf("longHead", 4);
  if (body4 == original.size() || body6 == original.size() ||
      tail4 == original.size() || head4 == original.size()) {
    return;
  }
  const auto equivalent = [&](Json changed) {
    Json expected = original;
    canonicalizeNoteSubmissionOrder(expected);
    canonicalizeNoteSubmissionOrder(changed);
    return expected == changed;
  };
  Json changed = original;
  std::swap(changed[body4], changed[body6]);
  expect(equivalent(changed),
         "different-depth note collection order does not change the rendered trace");
  changed = original;
  std::swap(changed[tail4], changed[head4]);
  expect(!equivalent(changed), "equal-depth note ordering remains observable");
  changed = original;
  changed[body4]["rect"][0] = original[body4]["rect"][0].get<double>() + 1.0;
  expect(!equivalent(changed), "note geometry changes remain observable");
  changed = original;
  changed.erase(changed.begin() + body4);
  expect(!equivalent(changed), "missing note primitives remain observable");
  changed = original;
  changed.insert(changed.begin() + body4, original[body4]);
  expect(!equivalent(changed), "duplicate note primitives remain observable");
  changed = original;
  std::swap(changed[0], changed[body4]);
  expect(!equivalent(changed), "moving a note across a pass boundary remains observable");
}

std::optional<float> submittedY(const ScenarioResult &scenario,
                                characterization::SubmissionKind kind,
                                long long timelineMicros, int lane) {
  const auto found = std::ranges::find_if(
      scenario.recorder.submissions,
      [kind, timelineMicros, lane](const auto &submission) {
        return submission.kind == kind &&
               submission.timelineMicros == timelineMicros &&
               submission.lane == lane;
      });
  if (found == scenario.recorder.submissions.end()) {
    return std::nullopt;
  }
  return found->rect.y;
}

Json buildCharacterization(const ScenarioResult &before,
                           const ScenarioResult &after) {
  const auto beforeProbe = submittedY(
      before, characterization::SubmissionKind::NormalNote, 2'250'000, 0);
  const auto afterProbe = submittedY(
      after, characterization::SubmissionKind::NormalNote, 2'250'000, 0);
  expect(beforeProbe.has_value() && afterProbe.has_value(),
         "the lane-cover response retains the same future probe note");

  return {
      {"schemaVersion", 1},
      {"fixtureId", "builtin-7k-16x9-v1"},
      {"provenance",
       {{"kind", "synthetic"},
        {"redistributable", true},
        {"beatorajaCommit", kBeatorajaCommit},
        {"renderer", "legacy BMSRenderer::render(RenderContext&,long long,long long)"},
        {"goldenPng", "builtin_7k_16x9.png"}}},
      {"surface",
       {{"drawableWidth", kDrawableWidth},
        {"drawableHeight", kDrawableHeight},
        {"logicalWidth", rendering::design_width},
        {"logicalHeight", rendering::design_height},
        {"backend", "Metal"},
        {"pixelFormat", "RGBA8"},
        {"channelTolerance", 2}}},
      {"chart", after.chart},
      {"configuration", configurationJson(after.state.configuration)},
      {"events", inputEventsJson()},
      {"frames", Json::array({scenarioJson(before), scenarioJson(after)})},
      {"laneCoverResponse",
       {{"before",
         {{"percent", before.coverPercent},
          {"noteVisibleUpperY",
           canonical(before.recorder.frames.front().noteVisibleUpperBound)},
          {"visibleReferenceBpm",
           canonical(before.recorder.frames.front().visibleReferenceBpm)},
          {"probeNoteY",
           beforeProbe.has_value() ? canonical(*beforeProbe) : 0.0}}},
        {"after",
         {{"percent", after.coverPercent},
          {"noteVisibleUpperY",
           canonical(after.recorder.frames.front().noteVisibleUpperBound)},
          {"visibleReferenceBpm",
           canonical(after.recorder.frames.front().visibleReferenceBpm)},
          {"probeNoteY",
           afterProbe.has_value() ? canonical(*afterProbe) : 0.0}}},
        {"dragProbe",
         {{"requestedPercent", kDraggedCoverPercent},
          {"renderX", canonical(after.dragRenderX)},
          {"renderY", canonical(after.dragRenderY)},
          {"grabOffset",
           after.handleGrabOffset.has_value()
               ? Json(canonical(*after.handleGrabOffset))
               : Json(nullptr)},
          {"returnedPercent", after.draggedCoverPercent}}}}},
  };
}

bool hasSubmission(const ScenarioResult &scenario,
                   characterization::SubmissionKind kind) {
  return std::ranges::any_of(
      scenario.recorder.submissions,
      [kind](const auto &submission) { return submission.kind == kind; });
}

void verifyBehavioralCoverage(const ScenarioResult &before,
                              const ScenarioResult &after) {
  expect(after.chart.at("laneOrder") == Json::array({7, 0, 1, 2, 3, 4, 5, 6}),
         "the fixture freezes the built-in 7-key scratch-first lane order");
  expect(after.state.lastJudge.judgement == Great &&
             after.state.lastJudgeVisualMicros == kRenderMicros &&
             after.state.combo == 24 && after.state.score == 123456 &&
             after.state.fastSlowMicros == 1'500,
         "HUD snapshot preserves the exact judge source/visual timing inputs");
  expect(after.state.lanes.size() == 8 &&
             !after.state.lanes.at(5).pressed &&
             after.state.lanes.at(5).pressMicros == 1'575'000 &&
             after.state.lanes.at(5).releaseMicros == 1'600'000,
         "lane event timestamps survive fanout in the scratch-first layout");
  expect(after.hasTouchBounds,
         "the production camera exposes gameplay touch bounds");
  expect(after.state.touches.size() == 1 &&
             after.state.touches.front().fingerId == 42 &&
             after.state.touches.front().songTimeMicros == 1'600'000,
         "HUD snapshot preserves deterministic touch timing");
  expect(after.draggedCoverPercent == kDraggedCoverPercent,
         "lane-cover drag deprojection returns the requested percent");
  expect(after.handleGrabOffset.has_value(),
         "the captured lane-cover handle center is hittable");

  for (const auto kind : {
           characterization::SubmissionKind::Background,
           characterization::SubmissionKind::JudgeLine,
           characterization::SubmissionKind::MeasureLine,
           characterization::SubmissionKind::NormalNote,
           characterization::SubmissionKind::InvisiblePrimitive,
           characterization::SubmissionKind::Mine,
           characterization::SubmissionKind::LongBody,
           characterization::SubmissionKind::LongTail,
           characterization::SubmissionKind::LongHead,
           characterization::SubmissionKind::LaneBeamPass,
           characterization::SubmissionKind::LaneCoverPass,
           characterization::SubmissionKind::StartIndicatorPass,
           characterization::SubmissionKind::JudgementIndicatorPass,
           characterization::SubmissionKind::GaugePass,
           characterization::SubmissionKind::HudPass,
           characterization::SubmissionKind::TouchPass,
       }) {
    const std::string message =
        "the semantic recorder covers the built-in " +
        submissionKindName(kind) + " pass";
    expect(hasSubmission(after, kind), message);
  }

  expect(before.recorder.frames.front().noteVisibleUpperBound >
             after.recorder.frames.front().noteVisibleUpperBound &&
             before.recorder.frames.front().rxhs >
                 after.recorder.frames.front().rxhs,
         "lane cover changes both the visible boundary and projection scale");
}

void verifyCapturedOverloadEquivalence(const ScenarioResult &legacy,
                                       const ScenarioResult &captured) {
  expect(legacy.state.clock.serial != 0 &&
             legacy.state.clock.serial == captured.state.clock.serial &&
             captured.state.clock.serial == captured.projection.frameSerial,
         "legacy, immutable state, and projection share a nonzero frame serial");
  expect(captured.state.notes.size() == captured.chart.at("notes").size(),
         "the immutable render state includes every modeled note state");
  const auto legacyTrace = scenarioJson(legacy);
  const auto capturedTrace = scenarioJson(captured);
  if (legacyTrace != capturedTrace) {
    std::cerr << "Captured trace differences: "
              << Json::diff(legacyTrace, capturedTrace).dump(2) << '\n';
  }
  expect(legacyTrace == capturedTrace,
         "captured-state overload matches the legacy characterization trace");

  expect(!legacy.rgba.empty() && legacy.rgba.size() == captured.rgba.size(),
         "legacy and captured-state renders produce comparable RGBA frames");
  if (legacy.rgba.size() == captured.rgba.size()) {
    std::size_t mismatches = 0;
    for (std::size_t index = 0; index < legacy.rgba.size(); ++index) {
      if (std::abs(static_cast<int>(legacy.rgba[index]) -
                   static_cast<int>(captured.rgba[index])) > 2) {
        ++mismatches;
      }
    }
    expect(mismatches == 0,
           "captured-state PNG matches legacy within channel tolerance 2");
  }

  expect(!captured.invisibleBeforeRender.isDead &&
             captured.invisibleBeforeRender.isPlayed &&
             captured.invisibleBeforeRender.playedTime ==
                 kInvisibleProbePlayedTime,
         "past invisible probe starts with non-default parser note state");
  expect(captured.invisibleAfterRender == captured.invisibleBeforeRender,
         "captured-state rendering does not mutate past invisible parser "
         "IsDead/IsPlayed/PlayedTime");
}

std::filesystem::path fixturePath(std::string_view filename) {
  return std::filesystem::path(ASOBMASHOW_SOURCE_DIR) / "tests" / "fixtures" /
         "gameplay_presentation" / filename;
}

void verifyOrUpdateJson(const Json &actual) {
  const auto path = fixturePath("builtin_timing_v1.json");
  const std::string serialized = actual.dump(2) + "\n";
  if (std::getenv("ASOBMASHOW_UPDATE_BUILTIN_GOLDEN") != nullptr) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << serialized;
    expect(output.good(), "updated timing characterization is written");
    return;
  }

  std::ifstream input(path, std::ios::binary);
  const std::string expected((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());
  expect(input.good() || input.eof(),
         "committed timing characterization can be read");
  auto expectedJson = Json::parse(expected, nullptr, false);
  if (!expectedJson.is_discarded()) {
    for (auto &frame : expectedJson.at("frames")) {
      canonicalizeNoteSubmissionOrder(frame.at("submissions"));
    }
  }
  const bool matches = !expectedJson.is_discarded() &&
                       expectedJson.dump(2) + "\n" == serialized;
  if (!matches && !expectedJson.is_discarded()) {
    std::cerr << "Golden trace differences: "
              << Json::diff(expectedJson, actual).dump(2) << '\n';
  }
  expect(matches,
         "legacy renderer depth-ordered characterization remains exact");
}

void verifyOrUpdatePng(std::span<const std::uint8_t> actual) {
  expect(actual.size() ==
             static_cast<std::size_t>(kDrawableWidth) * kDrawableHeight * 4U,
         "pixel readback has the exact RGBA byte count");
  if (actual.empty()) {
    return;
  }

  const auto path = fixturePath("builtin_7k_16x9.png");
  if (std::getenv("ASOBMASHOW_UPDATE_BUILTIN_GOLDEN") != nullptr) {
    std::filesystem::create_directories(path.parent_path());
    const unsigned error = lodepng::encode(
        path.string(), std::vector<std::uint8_t>(actual.begin(), actual.end()),
        kDrawableWidth, kDrawableHeight);
    expect(error == 0, "updated built-in renderer PNG encodes");
    return;
  }

  std::vector<std::uint8_t> expected;
  unsigned width = 0;
  unsigned height = 0;
  const unsigned error =
      lodepng::decode(expected, width, height, path.string());
  expect(error == 0, "committed built-in renderer PNG decodes");
  expect(width == kDrawableWidth && height == kDrawableHeight,
         "committed built-in renderer PNG dimensions are exact");
  if (error != 0 || width != kDrawableWidth || height != kDrawableHeight ||
      expected.size() != actual.size()) {
    return;
  }

  std::size_t mismatches = 0;
  for (std::size_t index = 0; index < actual.size(); ++index) {
    if (std::abs(static_cast<int>(actual[index]) -
                 static_cast<int>(expected[index])) > 2) {
      ++mismatches;
    }
  }
  if (mismatches != 0) {
    const auto actualPath = std::filesystem::temp_directory_path() / "asobmashow-builtin-actual.png";
    lodepng::encode(actualPath.string(),
                   std::vector<std::uint8_t>(actual.begin(), actual.end()),
                   kDrawableWidth, kDrawableHeight);
    std::cerr << "Built-in pixel mismatches: " << mismatches
              << "; actual image: " << actualPath << '\n';
  }
  expect(mismatches == 0,
         "built-in renderer pixels stay within per-channel tolerance 2");
}

void destroyRenderTarget(RenderTarget &target) {
  for (const auto view : rendering::kGameplayOutputViews) {
    bgfx::setViewFrameBuffer(view, BGFX_INVALID_HANDLE);
  }
  if (bgfx::isValid(target.framebuffer)) {
    bgfx::destroy(target.framebuffer);
  }
  if (bgfx::isValid(target.readback)) {
    bgfx::destroy(target.readback);
  }
  if (bgfx::isValid(target.output)) {
    bgfx::destroy(target.output);
  }
  target = {};
}

void verifyCustomNoteAppearance(const RenderTarget &target) {
  using Type = built_in_notes::Type;
  using Kind = characterization::SubmissionKind;
  built_in_notes::ModeStyles styles;
  styles[0][Type::Normal] = {0x12ABEF, 500};
  styles[5][Type::Mine] = {0x77CC55, 150};
  styles[4][Type::LongBodyOn] = {0xAA55EE, 50};
  styles[4][Type::LongTail] = {0xEECC11, 500};
  styles[6][Type::HellDamage] = {0xDD3366, 75};
  styles[7][Type::Normal] = {0x66DD88, 300};
  const auto legacy = renderScenario(target, kAfterCoverPercent, true,
      ScenarioRenderPath::Legacy, 2'200'000, 43, true, false, false, styles, {0x14EBCB, 500});
  const auto captured = renderScenario(target, kAfterCoverPercent, true,
      ScenarioRenderPath::Captured, 2'200'000, 43, true, false, false, styles, {0x14EBCB, 500});
  verifyCapturedOverloadEquivalence(legacy, captured);
  const auto find = [&](Kind kind, int lane) {
    return std::ranges::find_if(legacy.recorder.submissions, [=](const auto &submission) {
      return submission.kind == kind && submission.lane == lane;
    });
  };
  const auto normal = find(Kind::NormalNote, 0);
  const auto mine = find(Kind::Mine, 5);
  const auto body = find(Kind::LongBody, 4);
  const auto tail = find(Kind::LongTail, 4);
  expect(normal != legacy.recorder.submissions.end() &&
             std::abs(normal->rect.height - 100.0F / 128.0F) < 0.00001F,
         "normal thickness supports 500 percent of the unchanged 20-pixel base");
  expect(mine != legacy.recorder.submissions.end() &&
             std::abs(mine->rect.height - 30.0F / 128.0F) < 0.00001F,
         "mine thickness uses its own padded sprite region and lane setting");
  expect(body != legacy.recorder.submissions.end() &&
             std::abs(body->rect.width - 0.5F) < 0.00001F &&
             std::abs(body->rect.x - 5.25F) < 0.00001F,
         "custom long-note bodies are centered and narrowed within the lane");
  expect(tail != legacy.recorder.submissions.end() &&
             std::abs(tail->rect.height - 100.0F / 128.0F) < 0.00001F,
         "long-note tails support 500 percent of the shared 20-pixel base");
  const auto judgeLine = find(Kind::JudgeLine, -1);
  expect(judgeLine != legacy.recorder.submissions.end() &&
             std::abs(judgeLine->rect.height - 100.0F / 128.0F) < 0.00001F,
         "custom judge-line height reaches both rendering paths");
  const auto countColor = [](const auto &pixels, std::uint32_t rgb) {
    std::size_t count = 0;
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4)
      if (pixels[i] == ((rgb >> 16) & 255) && pixels[i + 1] == ((rgb >> 8) & 255) &&
          pixels[i + 2] == (rgb & 255)) ++count;
    return count;
  };
  for (const auto rgb : {0x12ABEFU, 0x77CC55U, 0xAA55EEU, 0x14EBCBU}) {
    expect(countColor(legacy.rgba, rgb) > 10 && countColor(captured.rgba, rgb) > 10,
           "custom RGB " + built_in_notes::colorHex(rgb) + " reaches both render paths (" +
               std::to_string(countColor(legacy.rgba, rgb)) + ", " +
               std::to_string(countColor(captured.rgba, rgb)) + " pixels)");
  }
}

void verifyColorPickerPixels(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  bgfx::touch(rendering::clear_view);
  ColorPickerView picker({1.0F / 3, 0.8F, 0.3F}, {});
  picker.setSize(600, 360);
  picker.setPosition(120, 120, YGPositionTypeAbsolute);
  picker.applyYogaLayout();
  rendering::UiBatchRenderer batch;
  batch.beginFrame();
  RenderContext context(batch);
  {
    RenderContext::UiBatchScope scope(context);
    picker.render(context);
  }
  const auto pixels = readPixels(target);
  const auto probe = [&](float x, float y, bool hueStrip) {
    const int px = static_cast<int>(x * rendering::ui_scale_x);
    const int py = static_cast<int>(y * rendering::ui_scale_y);
    const float uiX = (px + 0.5F) / rendering::ui_scale_x;
    const float uiY = (py + 0.5F) / rendering::ui_scale_y;
    const auto expected = hueStrip
        ? color_picker::toRgb({(uiX - 130) / 580, 1, 1})
        : color_picker::toRgb({1.0F / 3, (uiX - 130) / 580, 1 - (uiY - 130) / 288});
    const auto offset = (py * kDrawableWidth + px) * 4;
    for (int channel = 0; channel < 3; ++channel)
      expect(std::abs(int(pixels[offset + channel]) - int((expected >> (16 - 8 * channel)) & 255)) <= 3,
             "picker's rendered gradient matches the RGB color chosen at the same position");
  };
  for (const float x : {0.1F, 0.5F, 0.9F})
    for (const float y : {0.1F, 0.5F, 0.9F}) probe(130 + 580 * x, 130 + 288 * y, false);
  for (const float hue : {0.08F, 0.25F, 0.42F, 0.58F, 0.75F, 0.92F})
    probe(130 + 580 * hue, 452, true);
  if (const char *directory = std::getenv("ASOBMASHOW_BUILTIN_ARTIFACT_DIR")) {
    std::filesystem::create_directories(directory);
    expect(lodepng::encode((std::filesystem::path(directory) / "color-picker.png").string(),
                           pixels, kDrawableWidth, kDrawableHeight) == 0,
           "color picker inspection image encodes");
  }
}

void verifyColorPickerPopupPixels(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  bgfx::touch(rendering::clear_view);
  std::vector<ColorPickerPopup::Sample> samples{{.label = "S", .style = ColorPickerPopup::SampleStyle::Scratch}};
  for (int lane = 1; lane <= 7; ++lane) samples.push_back({.label = std::to_string(lane)});
  ColorPickerPopup popup(color_picker::fromRgb(0x3399CC), samples);
  popup.fitToViewport(rendering::window_width, rendering::window_height);
  rendering::UiBatchRenderer batch;
  batch.beginFrame();
  RenderContext context(batch);
  {
    RenderContext::UiBatchScope scope(context);
    popup.render(context);
  }
  const auto pixels = readPixels(target);
  auto *sample = popup.getChildren().front()->getChildren()[2]->getChildren()[1];
  const int x = int((sample->getX() + sample->getWidth() / 2) * rendering::ui_scale_x);
  const int y = int((sample->getY() + sample->getHeight() / 2) * rendering::ui_scale_y);
  const auto offset = (y * kDrawableWidth + x) * 4;
  expect(pixels[offset] == 0x33 && pixels[offset + 1] == 0x99 && pixels[offset + 2] == 0xCC,
         "popup note sample renders the exact draft RGB above the picker");
  if (const char *directory = std::getenv("ASOBMASHOW_BUILTIN_ARTIFACT_DIR")) {
    std::filesystem::create_directories(directory);
    expect(lodepng::encode((std::filesystem::path(directory) / "color-picker-popup.png").string(),
                           pixels, kDrawableWidth, kDrawableHeight) == 0,
           "color picker popup inspection image encodes");
  }
}

void verifyKeybombPreview(const RenderTarget &target) {
  keybomb::Style appearance;
  KeybombPreviewView preview(PGreat, [&] { return appearance; });
  preview.setSize(720, 220);
  preview.setPosition(120, 120, YGPositionTypeAbsolute);
  preview.applyYogaLayout();
  const auto render = [&](long long now) {
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    rendering::UiBatchRenderer batch;
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      preview.renderAt(context, now);
    }
    return readPixels(target);
  };
  const auto normal = render(80'000);
  expect(render(160'000) != normal, "inline burst and hold previews animate over time");
  appearance.color = 0xE83FA0;
  expect(render(80'000) != normal, "inline preview reads color edits without recreating the view");
  appearance = {true, 200, 100};
  expect(render(80'000) != normal, "inline preview reads size edits");
  appearance = {true, 100, 25};
  expect(render(80'000) != normal, "inline preview reads opacity edits");
  appearance = {false, 100, 100};
  const auto hidden = render(80'000);
  expect(hidden != normal && render(160'000) == hidden,
         "hidden keybomb preview leaves only stationary lane guides");
  appearance = {true, 100, 0};
  expect(render(80'000) == hidden, "zero-opacity preview matches hidden preview");
  preview.setSize(240, 160);
  preview.applyYogaLayout();
  const auto compactHidden = render(200'000);
  appearance = {true, 300, 100};
  const auto compactLarge = render(200'000);
  expect(compactLarge != compactHidden, "maximum-size compact preview remains visible");
  bool escaped = false;
  const int left = static_cast<int>(preview.getX() * rendering::ui_scale_x);
  const int top = static_cast<int>(preview.getY() * rendering::ui_scale_y);
  const int right = static_cast<int>((preview.getX() + preview.getWidth()) * rendering::ui_scale_x);
  const int bottom = static_cast<int>((preview.getY() + preview.getHeight()) * rendering::ui_scale_y);
  for (int y = 0; y < kDrawableHeight; ++y)
    for (int x = 0; x < kDrawableWidth; ++x) {
      if (x >= left && x < right && y >= top && y < bottom) continue;
      const auto offset = (y * kDrawableWidth + x) * 4;
      if (!std::equal(compactLarge.begin() + offset, compactLarge.begin() + offset + 3,
                      compactHidden.begin() + offset)) escaped = true;
    }
  expect(!escaped, "maximum-size compact preview never paints outside its bounds");
  if (const char *directory = std::getenv("ASOBMASHOW_BUILTIN_ARTIFACT_DIR")) {
    std::filesystem::create_directories(directory);
    expect(lodepng::encode((std::filesystem::path(directory) / "keybomb-preview.png").string(),
                           normal, kDrawableWidth, kDrawableHeight) == 0,
           "inline keybomb preview inspection image encodes");
  }
}

void verifyCompletionCelebration(const RenderTarget &target) {
  using completion_celebration::Achievement;
  configureGeometryAndViews(target.framebuffer);
  SyntheticChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(*fixture.chart, 0);
  PlayfieldVisualStateStore store(model);
  store.setConfiguration(presentationConfig(0));
  store.applyAuthorityUpdate(authorityFor(*fixture.chart, 0));
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 2500, true);
  PlayfieldProjection projector;
  rendering::UiBatchRenderer batch;
  std::uint64_t serial = 0;
  constexpr long long completionFrameMicros = 9'000'000;
  const auto render = [&](Achievement achievement, long long age) {
    bgfx::touch(rendering::clear_view);
    auto state = store.capture({.serial = ++serial, .visualTimeMicros = completionFrameMicros});
    state.completionCelebration = {achievement, completionFrameMicros - age};
    // Keep the background fixed to compare the actual native celebration only.
    renderer.configure(state.configuration);
    const auto projection = projector.project(model, state,
        {.latePoorTimingMicros = renderer.projectionLatePoorTimingMicros(),
         .builtInTraversal = renderer.builtInProjectionTraversal()});
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      renderer.render(context, state, projection);
    }
    return readPixels(target);
  };
  const auto baseline = render(Achievement::None, 0);
  const auto fullCombo = render(Achievement::FullCombo, 250'000);
  const auto perfect = render(Achievement::Perfect, 250'000);
  const auto finish = render(Achievement::Finish, 400'000);
  const auto max = render(Achievement::Max, 400'000);
  expect(max != baseline && max != perfect && max != fullCombo && max != finish,
         "MAX Focus renders distinct lettering, star, rings, and shard geometry");
  expect(render(Achievement::Max, 1'500'000) != max &&
             render(Achievement::Max, -1) == baseline &&
             render(Achievement::Max, 3'050'000) == baseline,
         "MAX uses captured time and clears completely after its approved exit");
  expect(finish != baseline && finish != fullCombo && finish != perfect,
         "Finish renders its own calm lettering and backdrop");
  expect(render(Achievement::Finish, 1'900'000) == baseline,
         "Finish clears completely after its shorter hold and exit");
  const auto waveStart = render(Achievement::Perfect, 50'000);
  const auto waveEnd = render(Achievement::Perfect, 650'000);
  const auto regionDiffers = [&](const auto &pixels, unsigned left, unsigned right) {
    for (unsigned y = 520; y < 540; ++y)
      for (unsigned x = left; x < right; ++x)
        for (unsigned channel = 0; channel < 3; ++channel) {
          const auto offset = (y * kDrawableWidth + x) * 4 + channel;
          if (pixels[offset] != baseline[offset]) return true;
        }
    return false;
  };
  expect(regionDiffers(waveStart, 450, 850) && !regionDiffers(waveEnd, 450, 850),
         "lane-space wave lights the lower field and clears at 650 ms while the title holds");
  expect(!regionDiffers(waveStart, 20, 60),
         "lane-space wave does not spill outside the projected playfield");
  expect(fullCombo != baseline && perfect != fullCombo,
         "native Rise renders distinct Full Combo and Perfect celebrations");
  expect(render(Achievement::Perfect, 650'000) != perfect,
         "native celebration advances with the captured visual clock");
  expect(render(Achievement::Perfect, 3'000'000) == baseline &&
             render(Achievement::FullCombo, -1) == baseline,
         "native celebration is absent before its event and after its exit");
  if (const char *directory = std::getenv("ASOBMASHOW_BUILTIN_ARTIFACT_DIR")) {
    std::filesystem::create_directories(directory);
    expect(lodepng::encode((std::filesystem::path(directory) / "completion-max.png").string(),
                           max, kDrawableWidth, kDrawableHeight) == 0,
           "native MAX inspection image encodes");
    expect(lodepng::encode((std::filesystem::path(directory) / "completion-finish.png").string(),
                           finish, kDrawableWidth, kDrawableHeight) == 0,
           "native Finish inspection image encodes");
    expect(lodepng::encode((std::filesystem::path(directory) / "completion-full-combo.png").string(),
                           fullCombo, kDrawableWidth, kDrawableHeight) == 0 &&
               lodepng::encode((std::filesystem::path(directory) / "completion-perfect.png").string(),
                           perfect, kDrawableWidth, kDrawableHeight) == 0,
           "native completion inspection images encode");
  }
  // Optional local motion capture; ordinary tests need only the boundary frames.
  if (const char *directory = std::getenv("ASOBMASHOW_COMPLETION_ANIMATION_DIR")) {
    for (const auto achievement : {Achievement::FullCombo, Achievement::Perfect, Achievement::Finish, Achievement::Max}) {
      const auto folder = std::filesystem::path(directory) /
          (achievement == Achievement::Max ? "max" : achievement == Achievement::Finish ? "finish" : achievement == Achievement::Perfect ? "perfect" : "full-combo");
      std::filesystem::create_directories(folder);
      for (int frame = 0; frame < 102; ++frame) {
        const auto pixels = render(achievement, frame * 1'000'000LL / 30 - 300'000);
        char name[32];
        std::snprintf(name, sizeof(name), "%03d.png", frame);
        expect(lodepng::encode((folder / name).string(), pixels, kDrawableWidth, kDrawableHeight) == 0,
               "native completion animation frame encodes");
      }
    }
  }
}

void verifyKeybombRendering(const RenderTarget &target) {
  const auto render = [&](Judgement judgement, keybomb::Style style = {},
                           long long age = 80'000, bool captured = false,
                           bool rightScratch = false, bool allJudgements = false,
                           bool reset = false, int holdLane = -1, bool holding = true,
                           bool pressed = true, long long renderMicros = kRenderMicros,
                           bool tailResolved = false) {
    configureGeometryAndViews(target.framebuffer);
    bgfx::touch(rendering::clear_view);
    SyntheticChartFixture fixture;
    if (holdLane >= 0) {
      for (auto *measure : fixture.chart->Measures) {
        for (auto *timeline : measure->TimeLines) {
          for (auto *note : timeline->Notes) {
            auto *head = dynamic_cast<bms_parser::LongNote *>(note);
            if (!head || head->IsTail()) continue;
            head->IsHolding = head->Lane == holdLane && holding;
            if (head->Lane == holdLane) {
              head->IsPlayed = true;
              head->Tail->IsPlayed = tailResolved;
              if (tailResolved) head->Tail->PlayedTime = head->Tail->Timeline->Timing;
            }
          }
        }
      }
    }
    const auto model = buildPlayfieldChartVisualModel(*fixture.chart, 0);
    PlayfieldVisualStateStore store(model);
    Judge judge(fixture.chart->Meta.Rank);
    BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 2500, false);
    Recorder recorder;
    renderer.setCharacterizationRecorder(&recorder);
    auto config = presentationConfig(0);
    config.laneBeamsEnabled = false;
    config.judgementIndicatorEnabled = false;
    config.scratchLaneOnRight = rightScratch;
    for (auto &entry : config.keybombs) entry = style;
    renderer.configure(config);
    store.setConfiguration(config);
    auto authority = authorityFor(*fixture.chart, 0);
    authority.startLaneIndicatorsVisible = false;
    store.applyAuthorityUpdate(authority);
    applyAuthority(renderer, authority);
    PlayfieldPresentationEventFanout events(store, renderer);
    const auto publish = [&](int lane, Judgement result) {
      events.onLaneJudge(lane, JudgeResult(result, 0), 1, 2,
                         {.visualTimeMicros = renderMicros - age}, false);
      // An empty press must not erase the judgement burst.
      events.onLanePressed(lane, JudgeResult(None, 0), renderMicros - 1000);
      events.onLaneReleased(lane, renderMicros);
    };
    if (holdLane >= 0) {
      events.onLanePressed(holdLane, JudgeResult(judgement, 0), renderMicros - age);
      if (!pressed) events.onLaneReleased(holdLane, renderMicros - 1);
    } else if (allJudgements) {
      int lane = 0;
      for (auto result : {PGreat, Great, Good, Bad, Poor, Kpoor}) publish(lane++, result);
    } else {
      publish(7, judgement);
    }
    if (reset) renderer.reset();
    rendering::UiBatchRenderer batch;
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      if (captured) {
        store.setNoteStates(captureNoteStates(*fixture.chart, model, renderMicros));
        const auto state = store.capture({.serial = 1, .visualTimeMicros = renderMicros,
                                          .gameplayTimeMicros = renderMicros});
        PlayfieldProjection projector;
        const auto projection = projector.project(model, state,
            {.includeInvisibleNotes = config.showInvisibleNotes,
             .latePoorTimingMicros = renderer.projectionLatePoorTimingMicros(),
             .builtInTraversal = renderer.builtInProjectionTraversal()});
        renderer.render(context, state, projection);
      } else {
        renderer.render(context, renderMicros, renderMicros);
      }
    }
    return readPixels(target);
  };
  const auto empty = render(None);
  expect(render(Poor) == empty && render(Poor, {true, 300, 100, 0xFFFFFF}) == empty,
         "POOR never renders a keybomb even with maximum visibility settings");
  expect(render(Poor, {}, 80'000, true) == empty,
         "captured replay POOR judgements do not render keybombs");
  const auto perfect = render(PGreat);
  expect(perfect != empty, "judgement keybomb renders with lane beams disabled");
  expect(render(PGreat, {false, 100, 100}) == empty &&
             render(PGreat, {true, 100, 0}) == empty,
         "hidden or zero-opacity keybomb contributes no rendered pixels");
  expect(render(PGreat, {}, -1) == empty && render(PGreat, {}, 500'000) == empty,
         "keybombs are absent before their event and after their lifetime");
  expect(render(PGreat, {}, 80'000, true) == perfect,
         "captured replay presentation renders the same burst as direct lane events");
  expect(render(PGreat, {}, 80'000, false, false, false, true) == empty,
         "renderer reset removes stale bursts");
  expect(render(PGreat, {true, 180, 100}) != perfect &&
             render(PGreat, {true, 100, 30}) != perfect,
         "keybomb size and opacity settings reach actual pixels");
  expect(render(PGreat, {true, 100, 100, 0xE83FA0}) != perfect,
         "custom keybomb color reaches actual pixels");
  const auto hold = [&](int lane, bool enabled, bool active = true, bool pressed = true,
                        long long now = 2'200'000, bool captured = false,
                        bool resolved = false, Judgement judgement = PGreat) {
    return render(judgement, {enabled, 100, 100, 0xE83FA0}, 800'000,
                  captured, false, false, false, lane, active, pressed, now, resolved);
  };
  for (int lane : {3, 4, 6}) {
    const auto lit = hold(lane, true);
    expect(lit != hold(lane, false), "LN, CN and HCN keep sparking after the head burst expires");
    expect(lit == hold(lane, true, true, true, 2'200'000, true),
           "captured and direct long-hold effects match");
    expect(hold(lane, true, true, true, 2'200'000, true, false, None) !=
               hold(lane, false, true, true, 2'200'000, true, false, None),
           "captured holds also render without a head judgement");
    expect(hold(lane, true, true, false) == hold(lane, false, true, false),
           "releasing a held lane stops its continuous sparks");
    expect(hold(lane, true, true, true, 4'300'000) ==
               hold(lane, false, true, true, 4'300'000),
           "holding a key beyond the long-note tail does not sustain sparks");
    expect(hold(lane, true, true, true, 2'200'000, false, true) ==
               hold(lane, false, true, true, 2'200'000, false, true),
           "resolved tails stop continuous sparks");
  }
  expect(hold(4, true, false) == hold(4, false, false),
         "an ordinary pressed key or broken CN does not sustain sparks");
  for (bool captured : {false, true})
    expect(hold(6, true, false, true, 1'600'000, captured) ==
               hold(6, false, false, true, 1'600'000, captured),
           "an inactive future HCN does not sparkle before its head time");
  expect(hold(6, true, false) != hold(6, false, false),
         "regrabbing an HCN resumes continuous sparks");
  expect(hold(3, true, true, true, 2'200'000, false, false, None) !=
             hold(3, false, true, true, 2'200'000, false, false, None),
         "classic holds without a published head judgement still sparkle");
  std::vector<std::vector<std::uint8_t>> variants;
  for (auto result : {PGreat, Great, Good, Bad, Kpoor}) {
    auto pixels = render(result);
    expect(pixels != empty, "supported judgements have visible keybombs");
    for (const auto &previous : variants)
      expect(pixels != previous, "judgements produce distinct rendered bursts");
    variants.push_back(std::move(pixels));
  }
  const auto checkSide = [&](bool right) {
    const auto background = render(None, {}, 80'000, false, right);
    const auto burst = render(PGreat, {}, 80'000, false, right);
    int left = kDrawableWidth, top = kDrawableHeight, edge = 0, bottom = 0;
    for (int y = 0; y < kDrawableHeight; ++y) {
      for (int x = 0; x < kDrawableWidth; ++x) {
        const auto offset = (y * kDrawableWidth + x) * 4;
        if (std::equal(burst.begin() + offset, burst.begin() + offset + 3,
                       background.begin() + offset)) continue;
        left = std::min(left, x); edge = std::max(edge, x);
        top = std::min(top, y); bottom = std::max(bottom, y);
      }
    }
    expect(left < edge && top < bottom &&
               (right ? left > kDrawableWidth / 2 : edge < kDrawableWidth / 2),
           "scratch keybomb follows the displayed scratch lane");
  };
  checkSide(false);
  checkSide(true);
  if (const char *directory = std::getenv("ASOBMASHOW_BUILTIN_ARTIFACT_DIR")) {
    std::filesystem::create_directories(directory);
    const auto pixels = render(PGreat, {}, 80'000, true, false, true);
    expect(lodepng::encode((std::filesystem::path(directory) / "keybombs.png").string(),
                           pixels, kDrawableWidth, kDrawableHeight) == 0,
           "keybomb comparison image encodes");
    for (int frame = 0; frame < 24; ++frame) {
      const auto animated = hold(4, true, true, true, 2'200'000 + frame * 40'000, true);
      expect(lodepng::encode((std::filesystem::path(directory) /
                             ("keybomb-hold-" + std::to_string(frame) + ".png")).string(),
                             animated, kDrawableWidth, kDrawableHeight) == 0,
             "moving long-hold frame encodes");
    }
    for (int frame = 0; frame < 10; ++frame) {
      const auto animated = render(PGreat, {}, frame * 40'000, true, false, true);
      expect(lodepng::encode((std::filesystem::path(directory) /
                             ("keybomb-motion-" + std::to_string(frame) + ".png")).string(),
                             animated, kDrawableWidth, kDrawableHeight) == 0,
             "keybomb animation frame encodes");
    }
  }
}

void verifyCustomLaneAppearance(const RenderTarget &target) {
  using Kind = characterization::SubmissionKind;
  const built_in_lane::Style style{0x44EE88, 500, 100};
  const auto render = [&](ScenarioRenderPath path, built_in_lane::Style appearance) {
    return renderScenario(target, 0, true, path, 2'200'000, 45, true, false, false,
                           {}, {}, false, appearance);
  };
  const auto legacy = render(ScenarioRenderPath::Legacy, style);
  const auto captured = render(ScenarioRenderPath::Captured, style);
  verifyCapturedOverloadEquivalence(legacy, captured);
  int lines = 0;
  for (const auto &submission : legacy.recorder.submissions) {
    if (submission.kind != Kind::MeasureLine) continue;
    ++lines;
    expect(std::abs(submission.rect.height - 0.25F) < 0.00001F,
           "custom measure-line thickness reaches rendered geometry");
  }
  expect(lines > 0, "custom measure-line test contains visible bar lines");
  auto recolored = style;
  recolored.measureLineColor = 0xEE4488;
  const auto pink = render(ScenarioRenderPath::Captured, recolored);
  std::size_t lineColorPixels = 0;
  for (std::size_t i = 0; i + 3 < captured.rgba.size(); i += 4)
    if (pink.rgba[i] > captured.rgba[i] + 30 && captured.rgba[i + 1] > pink.rgba[i + 1] + 30)
      ++lineColorPixels;
  expect(lineColorPixels > 10, "measure-line color reaches rendered pixels");
  auto transparentStyle = style;
  transparentStyle.backgroundOpacityPercent = 0;
  const auto transparent = render(ScenarioRenderPath::Legacy, transparentStyle);
  const auto transparentCaptured = render(ScenarioRenderPath::Captured, transparentStyle);
  verifyCapturedOverloadEquivalence(transparent, transparentCaptured);
  std::size_t backgroundPixels = 0;
  for (std::size_t i = 0; i + 3 < legacy.rgba.size(); i += 4)
    if (legacy.rgba[i] == 20 && legacy.rgba[i + 1] == 20 && legacy.rgba[i + 2] == 20 &&
        (transparent.rgba[i] != 20 || transparent.rgba[i + 1] != 20 || transparent.rgba[i + 2] != 20))
      ++backgroundPixels;
  expect(backgroundPixels > 1000, "lane background opacity changes only its fill behind gameplay");
}

void verifyScratchGradientAndPlainMines(const RenderTarget &target) {
  using Type = built_in_notes::Type;
  using Kind = characterization::SubmissionKind;
  built_in_notes::ModeStyles styles;
  styles[7][Type::Normal] = {0x3399CC, 300};
  styles[7][Type::Mine] = {0x12ABEF, 300};
  for (const bool mine : {false, true}) {
    const auto time = mine ? 2'200'000 : 1'500'000;
    const auto legacy = renderScenario(target, kAfterCoverPercent, true,
        ScenarioRenderPath::Legacy, time, 44, true, false, false, styles, {}, mine);
    const auto captured = renderScenario(target, kAfterCoverPercent, true,
        ScenarioRenderPath::Captured, time, 44, true, false, false, styles, {}, mine);
    verifyCapturedOverloadEquivalence(legacy, captured);
    if (const char *directory = std::getenv("ASOBMASHOW_BUILTIN_ARTIFACT_DIR")) {
      std::filesystem::create_directories(directory);
      const auto path = std::filesystem::path(directory) /
          (mine ? "scratch-mine.png" : "scratch-gradient.png");
      expect(lodepng::encode(path.string(), legacy.rgba, kDrawableWidth, kDrawableHeight) == 0,
             "scratch appearance inspection image encodes");
    }
    const auto submission = std::ranges::find_if(legacy.recorder.submissions, [mine](const auto &value) {
      return value.kind == (mine ? Kind::Mine : Kind::NormalNote) && value.lane == 7;
    });
    expect(submission != legacy.recorder.submissions.end(), "scratch appearance probe is visible");
    if (submission == legacy.recorder.submissions.end()) continue;
    const auto pixel = [&](float fraction) {
      const auto &rect = submission->rect;
      const auto screen = rendering::game_camera.project(
          {rect.x + rect.width * fraction, rect.y + rect.height * 0.5F, 0});
      const int x = std::clamp(static_cast<int>(screen.x), 0, int(kDrawableWidth) - 1);
      const int y = std::clamp(static_cast<int>(screen.y), 0, int(kDrawableHeight) - 1);
      const auto index = (y * kDrawableWidth + x) * 4;
      return std::array<int, 3>{legacy.rgba[index], legacy.rgba[index + 1], legacy.rgba[index + 2]};
    };
    if (mine) {
      for (const float position : {0.10F, 0.27F, 0.31F, 0.50F, 0.73F, 0.90F})
        expect(pixel(position) == std::array<int, 3>{0x12, 0xAB, 0xEF},
               "scratch mines stay flat across former stripe and gradient positions");
    } else {
      const auto left = pixel(0.10F);
      const auto sheenLeft = pixel(0.40F);
      const auto sheenRight = pixel(0.60F);
      const auto right = pixel(0.90F);
      expect(sheenLeft[0] > left[0] + 30 && sheenRight[0] > right[0] + 30 &&
                 std::abs(sheenLeft[0] - sheenRight[0]) < 30 &&
                 sheenLeft[0] < 150 && sheenRight[0] < 150,
             "scratch sheen is broad and softly shaded without a sharp white hotspot");
      expect(pixel(0.30F)[0] > pixel(0.22F)[0] + 10,
             "scratch colors interpolate within a segment instead of forming flat bands");
    }
  }
}

void verifyScratchlessChartEligibility() {
  for (int mode : {5, 7}) {
    for (int content = 0; content < 9; ++content) {
      bms_parser::Chart chart;
      chart.Meta.KeyMode = mode;
      auto *measure = new bms_parser::Measure();
      auto *timeline = new bms_parser::TimeLine(16, false);
      measure->TimeLines.push_back(timeline);
      chart.Measures.push_back(measure);
      switch (content) {
      case 0: break;
      case 1: timeline->SetInvisibleNote(7, new bms_parser::Note(1)); break;
      case 2: timeline->SetLandmineNote(7, new bms_parser::LandmineNote(10)); break;
      case 3: timeline->SetNote(7, new bms_parser::LongNote(1, bms_parser::LongNoteType::LongNote)); break;
      case 4: chart.Meta.TotalScratchNotes = 1; break;
      case 5: chart.Meta.TotalBackSpinNotes = 1; break;
      case 6: chart.Meta.IsDP = true; break;
      case 7: timeline->SetNote(7, new bms_parser::Note(1)); break;
      case 8:
        timeline->SetInvisibleNote(7, new bms_parser::Note(1));
        timeline->SetNote(7, new bms_parser::Note(1));
        break;
      }
      expect(gameplay::presentationKeyMode(chart) == (content <= 1 ? -mode : mode),
             "scratchless selection ignores invisible scratches but retains playable scratches, mines and DP");
      expect(chart.Meta.KeyMode == mode,
             "presentation selection never mutates chart/replay key-mode identity");
    }
  }
  for (int mode : {4, 6, 8, 9, 10, 14, 24, 48}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = mode;
    expect(gameplay::presentationKeyMode(chart) == mode,
           "only 5K1S and 7K1S are eligible for automatic scratchless selection");
  }
}

void verifyKeyboardLanePresentation(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  for (const int mode : {24, 48}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = mode;
    chart.Meta.IsDP = mode == 48;
    chart.Meta.Bpm = 120;
    const int count = mode == 24 ? 26 : 52;
    auto *measure = new bms_parser::Measure();
    auto *timeline = new bms_parser::TimeLine(count, false);
    timeline->Bpm = 120;
    for (int lane = 0; lane < count; ++lane) {
      timeline->SetNote(lane, new bms_parser::Note(bms_parser::Parser::NoWav));
    }
    measure->TimeLines.push_back(timeline);
    chart.Measures.push_back(measure);
    Judge judge(chart.Meta.Rank);
    BMSRenderer renderer(&chart, judge.timingWindows, 500, false);
    auto config = presentationConfig(0);
    config.hideEmptyScratchLane = true;
    config.scratchLaneOnRight = true;
    renderer.configure(config);
    const auto layout = renderer.touchLayout();
    expect(layout.laneCount == count && layout.lanes.size() == count,
           "keyboard rendering exposes every key and wheel lane");
    for (std::size_t lane = 0; lane < layout.lanes.size(); ++lane) {
      expect(layout.lanes[lane] == lane,
             "keyboard visual order retains the dense per-player wheel positions");
    }
    expect(std::ranges::none_of(layout.scratch, [](bool scratch) { return scratch; }),
           "keyboard wheel regions remain ordinary tap and hold targets");
  }
}

void verifyEmptyScratchLanePresentation(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  for (int mode : {5, 7}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = mode;
    chart.Meta.Bpm = 120;
    auto *measure = new bms_parser::Measure();
    auto *timeline = new bms_parser::TimeLine(8, false);
    timeline->Bpm = 120;
    timeline->SetNote(0, new bms_parser::Note(1));
    measure->TimeLines.push_back(timeline);
    chart.Measures.push_back(measure);
    Judge judge(chart.Meta.Rank);
    BMSRenderer renderer(&chart, judge.timingWindows, 500, false);
    auto config = presentationConfig(0);
    config.hideEmptyScratchLane = true;
    renderer.configure(config);
    const auto hidden = renderer.touchLayout();
    expect(hidden.laneCount == mode && hidden.lanes == chart.Meta.GetKeyLaneIndices() &&
               std::ranges::none_of(hidden.scratch, [](bool scratch) { return scratch; }),
           "empty scratch is removed from built-in geometry and touch lanes");
    config.scratchLaneOnRight = true;
    renderer.configure(config);
    expect(renderer.touchLayout().lanes == hidden.lanes,
           "moving scratch cannot reintroduce a hidden lane");
    config.hideEmptyScratchLane = false;
    renderer.configure(config);
    expect(renderer.touchLayout().laneCount == mode + 1,
           "built-in option can restore the empty scratch lane");
    // Metadata can be stale after modifiers: scan actual lane content too.
    timeline->SetNote(7, new bms_parser::Note(2));
    BMSRenderer scratched(&chart, judge.timingWindows, 500, false);
    config.hideEmptyScratchLane = true;
    renderer.configure(config);
    renderer.reset();
    expect(renderer.touchLayout().laneCount == mode + 1,
           "practice modifiers restore scratch visibility at the next attempt");
    scratched.configure(config);
    expect(scratched.touchLayout().laneCount == mode + 1,
           "scratch content is never hidden even with stale zero metadata counts");
  }
}

void verifyVisibleTimeDurationUsesMilliseconds() {
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 1'001, false);
  renderer.configure({.visibleTimeDurationMilliseconds = 1'001});

  const auto traversal = renderer.projectionTraversal();
  constexpr float expectedHispeed = 240000.0F / 120.0F / 1001.0F;
  expect(std::abs(traversal.configuredHispeed - expectedHispeed) < 0.00001F,
         "1001 ms visible duration is not rounded through a green number before "
         "calculating note speed");

  // Practice can modify the chart in place between attempts.
  const auto followsBpm = [&](float bpm) {
    const float actual = renderer.projectionTraversal().configuredHispeed;
    return std::abs(actual - 240000.0F / bpm / 1001.0F) < 0.00001F;
  };
  renderer.setHiSpeedFixMode(AppSettings::HiSpeedFixMode::Max);
  expect(followsBpm(180.0F), "without a live override MAX uses the chart's peak BPM");
  fixture.chart->Meta.MaxBpm = 240.0;
  for (auto *row : fixture.chart->Measures.front()->TimeLines) {
    if (row->Bpm == 120.0) row->Bpm = 150.0;
  }
  renderer.reset();
  expect(followsBpm(240.0F), "reset refreshes the MAX Hi-Speed reference");
  renderer.setHiSpeedFixMode(AppSettings::HiSpeedFixMode::Main);
  expect(followsBpm(150.0F), "reset refreshes the weighted MAIN Hi-Speed reference");
}

void verifyGreenNumberUsesLiveConfiguredHispeed() {
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, false);
  renderer.configure({.visibleTimeDurationMilliseconds = 500,
                      .configuredHispeed = 6.06F,
                      .hispeedMultiplier = 1.0F});
  renderer.setCurrentBpm(120.0);

  expect(renderer.effectiveVisibleTimeGreenNumber() == 198,
         "the live green number uses the exact configured Hi-Speed that "
         "controls note travel");
}

void verifyLogicalJudgementLine(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  const auto chart = settings_scene::makeCalibrationChart(7);
  Judge judge(chart->Meta.Rank);
  BMSRenderer renderer(chart.get(), judge.timingWindows, 500, false);
  RenderContext context;
  for (const auto delta : {std::optional<double>(0.01), std::optional<double>(-0.01),
                            std::optional<double>()}) {
    auto config = presentationConfig(0);
    config.logicalJudgementScrollDelta = delta;
    renderer.configure(config);
    const auto traversal = renderer.projectionTraversal();
    Recorder recorder;
    renderer.setCharacterizationRecorder(&recorder);
    renderer.render(context, 1'000'000, 1'000'000);
    const auto line = std::ranges::find(recorder.submissions,
        characterization::SubmissionKind::LogicalJudgeLine, &characterization::Submission::kind);
    expect((line != recorder.submissions.end()) == delta.has_value(),
           "logical judgement line is submitted only while enabled");
    if (line != recorder.submissions.end())
      expect(std::abs(line->rect.y - (traversal.judgeY + *delta * traversal.rxhs)) < 1e-5 &&
                 line->rect.height < recorder.frames.back().noteRenderWidth * 0.02F,
             "logical line uses the exact note traversal scale and stays thin");
    renderer.setCharacterizationRecorder(nullptr);
    bgfx::frame();
  }
}

// The scene lifetime and disk persistence boundary are substituted. Extracted
// editors, popup wiring, preview synchronization, widgets, renderer, camera,
// input handler, and logical input pipeline are production code.
using namespace settings_scene;
struct SettingsScene {
  struct {
    struct : AppSettings {
      float width = 8.0F;
      float playAreaWidthForKeyMode(int) const { return width; }
    } settings;
    struct ProfileManager {
      struct Profile { std::string displayName = "Preview player"; } profile;
      const Profile &activeProfile() const { return profile; }
    } profileManager;
    std::atomic<int> currentFramesPerSecond{60};
    std::atomic<std::int64_t> applicationUptimeMillis{1234};
    std::string irAccountNameSnapshot() const { return {}; }
  } context;
  bms_parser::Chart *previewChart = nullptr;
  BMSRenderer *previewRenderer = nullptr;
  std::unique_ptr<PlayfieldPresentation> previewPresentation;
  std::unique_ptr<gameplay::RealtimeTouchInputRouter> previewTouchRouter;
  std::uint64_t previewTouchLayoutRevision = 0;
  std::optional<SDL_FingerID> previewLaneCoverFinger;
  bool previewLaneCoverMouse = false;
  bool previewLaneCoverChanged = false;
  float previewLaneCoverGrabOffset = 0;
  std::vector<bms_parser::Note *> previewGameplayNotes;
  std::vector<ChartVisualId> previewVisualIds;
  std::uint64_t previewNoteRevision = 0;
  RhythmInputHandler *previewInputHandler = nullptr;
  PlayfieldVisualStateStore *previewVisualStateStore = nullptr;
  built_in_notes::SharedModeStyles previewNoteStyles;
  judgement_indicator::SharedColorization previewIndicatorColors;
  std::function<void(PlayfieldPresentationConfig &)> appearanceColorPreview;
  std::function<void(std::uint32_t)> appearanceColorApply;
  std::unique_ptr<ColorPickerPopup> appearanceColorPopup;
  OverlayPortal *overlayPortal = nullptr;
  std::unique_ptr<GameplayGaugeRules> previewGaugeRules;
  std::unique_ptr<gameplay::GameplayDefinition> previewDefinition;
  std::unique_ptr<gameplay::GameplaySimulation> previewSimulation;
  std::unique_ptr<PlayfieldProjection> previewProjection;
  const PlayfieldChartVisualModel *previewChartVisualModel = nullptr;
  std::unique_ptr<PlayfieldVisualState> previewCapturedVisualState;
  std::uint64_t previewFrameSerial = 0;
  int previewKeyMode = 7;
  bool calibrationActive = false;
  bool calibrationLogicalJudgementLine = false;
  bool calibrationDisplay = false;
  bool calibrationNotesHidden = false;
  bool calibrationFeedbackHidden = false;
  int calibrationAudioOffsetMs = 0;
  int calibrationVisualOffsetMs = 0;
  void updateCalibration() { std::abort(); }
  std::vector<std::pair<long long, long long>> calibrationTaps;
  void recordCalibrationTap(long long raw, long long note) { calibrationTaps.emplace_back(raw, note); }
  void playCalibrationKeysound() {}
  long long previewInputTimeMicros(double) const { return previewElapsedMicros; }
  bool previewActive = true;
  bool previewPaused = false;
  bool previewAutoPlay = false;
  bool previewRandomTiming = false;
  std::mt19937 previewAutoPlayRandom{42};
  std::vector<settings_scene::PreviewAutoPlayEvent> previewAutoPlayEvents;
  std::size_t previewAutoPlayNextEvent = 0;
  long long previewElapsedMicros = 0;
  std::unique_ptr<PlayfieldPresentationEventFanout> previewPresentationEvents;
  std::map<Judgement, int> previewJudgeCount;
  int previewComboBreak = 0;
  int previewMaximumCombo = 24;
  int previewCombo = 24;
  int previewPassedNotes = 12;
  int previewScore = 0;
  std::map<Judgement, PlayfieldJudgementFastSlowCount> previewJudgeFastSlowCount;
  void syncPreviewInputLayout();
  void syncPreviewPresentationConfiguration();
  void closeAppearanceColorPopup();
  void syncAppearanceColorPopup();
  void appendAppearanceColorPicker(View *, const LayoutMetrics &, const std::string &,
      std::uint32_t, std::vector<ColorPickerPopup::Sample>,
      std::function<void(std::uint32_t)>, std::function<void(std::uint32_t)>);
  void appendBuiltInNoteControls(View *, const LayoutMetrics &, int);
  void appendBuiltInJudgeLineControls(View *, const LayoutMetrics &, int);
  void appendBuiltInMeasureLineControls(View *, const LayoutMetrics &, int);
  void appendBuiltInLanePercentControl(View *, const LayoutMetrics &, int,
      const i18n::Text &, int built_in_lane::Style::*, const i18n::Text &);
  std::map<int, std::set<int>> builtInNoteLanes;
  int builtInNoteType = 0;
  std::string builtInNoteDropdown;
  std::map<std::string, color_picker::Hsv> appearanceColorPickers;
  std::string appearanceColorPopupId;
  int lastLayoutWidth = 0;
  int settingsCommits = 0;
  void persistSettings() { ++settingsCommits; }
  void destroyPreviewInputHandler() {}
  void syncPreviewTouchLayout();
  bool handlePreviewLaneCoverEvent(SDL_Event &event, bool capturedOnly = false);
  void cancelPreviewLaneCoverDrag();
  void forwardPreviewInputEvent(SDL_Event &event);
  void syncPreviewAuthority();
  void resetPreviewHudSample();
  void capturePreviewVisualState();
  PlayfieldProjectionResult projectPreviewFrame();
  settings_scene::PreviewEndAnimation previewEndAnimation;
  int previewRestartCount = 0;
  void resetPreviewSimulation() { ++previewRestartCount; previewElapsedMicros = 0; }
  void advancePreviewPlayback(float dt);
  void advancePreviewSimulation();
  void consumePreviewTransactions(std::span<const gameplay::GameplayInputResult>);
  bms_parser::Note *pressLane(int, double);
  bms_parser::Note *pressLane(int, int, double);
  bms_parser::Note *releaseLane(int, double, bool = false);
  void publishPreviewJudgement(const JudgeResult &, long long, int lane = -1);
};
using settings_scene::kPreviewBpm;
using settings_scene::kPreviewLoopMicros;
using settings_scene::previewLaneCoverAuthority;
using settings_scene::previewFrameClock;
using settings_scene::applyPreviewPlayerConfiguration;
#include "settings_preview_input.inc"

template <typename T> std::vector<T *> descendants(View &root) {
  std::vector<T *> result;
  const auto visit = [&](auto &&self, View *view) -> void {
    if (auto *match = dynamic_cast<T *>(view)) result.push_back(match);
    for (auto *child : view->getChildren()) self(self, child);
  };
  visit(visit, &root);
  return result;
}

void clickAppearanceButton(View &dispatch, Button &button) {
  SDL_Event event{};
  event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  event.button.button = SDL_BUTTON_LEFT;
  event.button.x = int((rendering::ui_offset_x +
      (button.getX() + button.getWidth() / 2) * rendering::ui_scale_x) / rendering::widthScale);
  event.button.y = int((rendering::ui_offset_y +
      (button.getY() + button.getHeight() / 2) * rendering::ui_scale_y) / rendering::heightScale);
  dispatch.handleEvents(event);
  event.type = SDL_EVENT_MOUSE_BUTTON_UP;
  dispatch.handleEvents(event);
}

void verifyPausedAppearanceDraftUpdatesAndRestoresPreview() {
  using Editor = void (SettingsScene::*)(View *, const LayoutMetrics &, int);
  const std::array<Editor, 3> editors{&SettingsScene::appendBuiltInNoteControls,
      &SettingsScene::appendBuiltInJudgeLineControls,
      &SettingsScene::appendBuiltInMeasureLineControls};
  for (const int keyMode : {7, -7}) {
    for (std::size_t editor = 0; editor < editors.size(); ++editor) {
      for (const bool confirm : {false, true}) {
        const auto chart = settings_scene::makePreviewChart(keyMode);
        const auto model = buildPlayfieldChartVisualModel(*chart, 0);
        PlayfieldVisualStateStore store(model);
        Judge judge(chart->Meta.Rank);
        OverlayPortal portal;
        SettingsScene scene;
        scene.overlayPortal = &portal;
        scene.previewKeyMode = keyMode;
        scene.previewPaused = true;
        scene.previewChart = chart.get();
        scene.previewVisualStateStore = &store;
        auto renderer = std::make_unique<BMSRenderer>(chart.get(), judge.timingWindows, 500, true);
        scene.previewRenderer = renderer.get();
        scene.previewPresentation = std::move(renderer);
        auto &saved = scene.context.settings.presentation();
        saved.skin.follow7K1S = true;
        scene.builtInNoteLanes[keyMode] = {0, 1};
        saved.builtInNotes[7][0][built_in_notes::Type::Normal] = {0x123456, 140};
        saved.builtInNotes[7][1][built_in_notes::Type::Normal] = {0x345678, 160};
        saved.builtInNotes[7][2][built_in_notes::Type::Normal] = {0x56789A, 180};
        saved.builtInJudgeLines[7] = {0x234567, 150};
        saved.builtInLanes[7].measureLineColor = 0x345678;
        saved.builtInLanes[7].measureLineThicknessPercent = 170;
        scene.syncPreviewPresentationConfiguration();
        const auto savedColor = [&]() {
          if (editor == 0) return saved.builtInNotes.at(7).at(0).at(built_in_notes::Type::Normal).color;
          if (editor == 1) return saved.builtInJudgeLines.at(7).color;
          return saved.builtInLanes.at(7).measureLineColor;
        };
        const auto previewColor = [&]() {
          const auto frame = store.captureForPresentation({.serial = 1});
          if (editor == 0) return built_in_notes::resolve(frame.configuration.builtInNotes, 0,
              built_in_notes::Type::Normal, built_in_notes::Palette::Gray).color;
          if (editor == 1) return frame.configuration.builtInJudgeLine.color;
          return frame.configuration.builtInLane.measureLineColor;
        };
        const auto buildEditor = [&]() {
          auto body = std::make_unique<View>(0, 0, 1000, 5000);
          (scene.*editors[editor])(body.get(), LayoutMetrics{}, keyMode);
          return body;
        };
        const auto openPicker = [&](View &body) {
          Button *palette = nullptr;
          for (auto *button : descendants<Button>(body)) {
            auto *label = dynamic_cast<TextView *>(button->getContentView());
            if (label && label->getText() == ui_icons::textForCodepoint(ui_icons::kPalette))
              palette = button;
          }
          expect(palette != nullptr, "production appearance editor exposes the palette action");
          if (palette) clickAppearanceButton(*palette, *palette);
          expect(scene.appearanceColorPopup && portal.isPresented(scene.appearanceColorPopup.get()),
                 "palette action presents the production color popup through the scene portal");
        };
        const auto initial = savedColor();
        auto body = buildEditor();
        openPicker(*body);
        if (!scene.appearanceColorPopup) continue;
        const auto pickers = descendants<ColorPickerView>(*scene.appearanceColorPopup);
        expect(pickers.size() == 1, "appearance popup contains one live color picker");
        if (pickers.empty()) continue;
        auto *picker = pickers.front();
        SDL_Event drag{};
        drag.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        drag.button.button = SDL_BUTTON_LEFT;
        drag.button.x = int((rendering::ui_offset_x +
            (picker->getX() + picker->getWidth() / 2) * rendering::ui_scale_x) / rendering::widthScale);
        drag.button.y = int((rendering::ui_offset_y +
            (picker->getY() + 15) * rendering::ui_scale_y) / rendering::heightScale);
        portal.handleEvents(drag);
        const auto draft = color_picker::toRgb(picker->value());
        expect(draft != initial && previewColor() == draft && savedColor() == initial &&
                   scene.settingsCommits == 0,
               "real editor callbacks publish drafts to paused gameplay before mouse release without saving");
        drag.type = SDL_EVENT_MOUSE_BUTTON_UP;
        portal.handleEvents(drag);
        const auto actions = descendants<Button>(*scene.appearanceColorPopup);
        expect(actions.size() == 2, "popup provides Cancel and Confirm");
        if (actions.size() != 2) continue;
        auto *popup = scene.appearanceColorPopup.get();
        clickAppearanceButton(portal, *actions[confirm ? 1 : 0]);
        scene.syncAppearanceColorPopup();
        const auto expected = confirm ? draft : initial;
        expect(!scene.appearanceColorPopup && !scene.appearanceColorPreview &&
                   !scene.appearanceColorApply && !portal.isPresented(popup),
               "scene dispatch closes the popup and clears temporary callbacks and portal registration");
        expect(savedColor() == expected && previewColor() == expected &&
                   scene.settingsCommits == (confirm ? 1 : 0),
               "Confirm persists precisely the draft once; Cancel restores saved paused gameplay");
        expect(!confirm || scene.lastLayoutWidth == -1,
               "Confirm requests rebuilt appearance controls");
        expect(saved.builtInNotes.at(7).at(0).at(built_in_notes::Type::Normal).thickness == 140 &&
                   saved.builtInNotes.at(7).at(1).at(built_in_notes::Type::Normal).thickness == 160 &&
                   saved.builtInNotes.at(7).at(2).at(built_in_notes::Type::Normal).color == 0x56789A &&
                   saved.builtInJudgeLines.at(7).heightPercent == 150 &&
                   saved.builtInLanes.at(7).measureLineThicknessPercent == 170 &&
                   !saved.builtInNotes.contains(-7),
               "color confirmation preserves dimensions, unselected lanes, and Follow storage");
        if (editor == 0 && confirm)
          expect(saved.builtInNotes.at(7).at(1).at(built_in_notes::Type::Normal).color == draft,
                 "note popup confirmation applies to every selected lane");
        body = buildEditor();
        openPicker(*body);
        if (scene.appearanceColorPopup) {
          const auto reopened = descendants<ColorPickerView>(*scene.appearanceColorPopup);
          expect(reopened.size() == 1 && color_picker::toRgb(reopened.front()->value()) == expected,
                 "rebuilt editor reopens with the committed color or the restored saved color after Cancel");
          scene.closeAppearanceColorPopup();
        }
      }
    }
  }
}

struct PreviewRecordingControl : IRhythmControl {
  std::vector<int> presses;
  std::vector<int> releases;
  std::vector<bool> backSpins;
  bms_parser::Note *pressLane(int lane, double) override {
    presses.push_back(lane);
    return nullptr;
  }
  bms_parser::Note *pressLane(int lane, int, double delay) override {
    return pressLane(lane, delay);
  }
  bms_parser::Note *releaseLane(int lane, double, bool backSpin) override {
    releases.push_back(lane);
    backSpins.push_back(backSpin);
    return nullptr;
  }
};

void verifyLegacyAuthoredSkinTouchRouting() {
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  SyntheticChartFixture fixture;
  fixture.chart->Meta.KeyMode = 7;
  const auto profile = makeDefaultInputProfile();
  PreviewRecordingControl control;
  RhythmInputHandler handler(&control, fixture.chart->Meta, registry, profile,
                             makeGameplayInputScopes(7));
  gameplay::RealtimeTouchLayout layout;
  layout.revision = 1;
  layout.laneRegions = {
      {.bottomLeft = {.2F, .8F}, .bottomRight = {.3F, .8F},
       .topLeft = {.2F, .2F}, .topRight = {.3F, .2F}, .lane = 3},
      {.bottomLeft = {.7F, .8F}, .bottomRight = {.8F, .8F},
       .topLeft = {.7F, .2F}, .topRight = {.8F, .2F}, .lane = 7,
       .scratch = true}};
  handler.setTouchLaneLayout(layout);
  const auto uiPoint = [](float x, float y) {
    Vector3 point{0, 0, 0};
    rendering::normalizedToUiNormalized(x, y, point.x, point.y);
    return point;
  };
  const auto key = uiPoint(.25F, .5F);
  handler.onFingerDown(100, key);
  handler.setTouchLaneLayout(layout);
  expect(control.presses == std::vector<int>{3} && control.releases.empty(),
         "legacy touch presses authored skin lane and survives frame publication");
  handler.onFingerUp(100, key);
  expect(control.releases == std::vector<int>{3},
         "legacy authored touch releases its original logical lane");
  control.presses.clear(); control.releases.clear();
  handler.onFingerDown(101, uiPoint(.5F, .5F));
  handler.onFingerUp(101, uiPoint(.5F, .5F));
  expect(control.presses.empty(), "legacy touch in authored skin gap remains inert");
  handler.onFingerDown(102, uiPoint(.75F, .5F));
  expect(control.presses.empty(), "legacy authored scratch waits for movement");
  handler.onFingerMove(102, uiPoint(.75F, .4F));
  handler.onFingerUp(102, uiPoint(.75F, .4F));
  expect(control.presses == std::vector<int>{7} &&
             control.releases == std::vector<int>{7},
         "authored scratch flick retains logical input ownership through lift");
}

void verifyPreviewInputLanePosition(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  const auto profile = makeDefaultInputProfile();
  for (const int keyMode : {5, 7, 10, 14}) {
    SyntheticChartFixture fixture;
    fixture.chart->Meta.KeyMode = keyMode;
    Judge judge(fixture.chart->Meta.Rank);
    BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, true);
    PreviewRecordingControl control;
    RhythmInputHandler handler(&control, fixture.chart->Meta, registry, profile,
                               makeGameplayInputScopes(keyMode));
    SettingsScene scene;
    scene.previewChart = fixture.chart.get();
    scene.previewRenderer = &renderer;
    scene.previewInputHandler = &handler;
    for (const auto dimensions : {std::pair{1280, 720}, std::pair{720, 1280}}) {
      rendering::updateUIScale(dimensions.first, dimensions.second);
      rendering::game_camera.setViewRect(0, 0, dimensions.first, dimensions.second)
          .setAspectRatio(float(dimensions.first) / dimensions.second);
      for (const bool right : {false, true, false, true}) {
        auto config = presentationConfig(0);
        config.scratchLaneOnRight = right;
        config.playAreaWidth = right ? 6.0F : 8.0F;
        renderer.configure(config);
        scene.context.settings.width = config.playAreaWidth;
        scene.syncPreviewInputLayout();
        const std::vector<int> expected = keyMode == 5
            ? (right ? std::vector<int>{0, 1, 2, 3, 4, 7} : std::vector<int>{7, 0, 1, 2, 3, 4})
            : keyMode == 7
            ? (right ? std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7} : std::vector<int>{7, 0, 1, 2, 3, 4, 5, 6})
            : keyMode == 10 ? std::vector<int>{7, 0, 1, 2, 3, 4, 8, 9, 10, 11, 12, 15}
                            : std::vector<int>{7, 0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15};
        for (std::size_t i = 0; i < expected.size(); ++i) {
          const float x = gameplay_geometry::playAreaLeft(config.playAreaWidth) +
              (float(i) + 0.5F) * config.playAreaWidth / expected.size();
          const auto screen = rendering::game_camera.project({x, 0.0F, 0.0F});
          expect(handler.touchToLane({screen.x, screen.y, 0}) == expected[i],
                 "preview hit testing follows the displayed lane order after live changes");
          const Vector3 finger{screen.x / rendering::render_width,
                               screen.y / rendering::render_height, 0};
          control.presses.clear();
          control.releases.clear();
          handler.onFingerDown(42, finger);
          if (expected[i] == 7 || expected[i] == 15) {
            expect(control.presses.empty(), "scratch waits for a flick rather than pressing a key");
            handler.onFingerMove(42, {finger.x, finger.y - 0.1F, 0});
          }
          handler.onFingerUp(42, finger);
          expect(control.presses == std::vector<int>{expected[i]} &&
                     control.releases == std::vector<int>{expected[i]},
                 "preview taps and scratch flicks press and release the visible raw lane");
        }
        const auto keyIndex = std::ranges::find(expected, 0) - expected.begin();
        const float keyX = gameplay_geometry::playAreaLeft(config.playAreaWidth) +
            (float(keyIndex) + 0.5F) * config.playAreaWidth / expected.size();
        const auto screen = rendering::game_camera.project({keyX, 0.0F, 0.0F});
        const Vector3 heldFinger{screen.x / rendering::render_width,
                                 screen.y / rendering::render_height, 0};
        control.presses.clear();
        control.releases.clear();
        handler.onFingerDown(43, heldFinger);
        scene.syncPreviewInputLayout();
        expect(control.presses == std::vector<int>{0} && control.releases.empty(),
               "unchanged preview layout preserves held input");
        config.scratchLaneOnRight = !right;
        renderer.configure(config);
        scene.syncPreviewInputLayout();
        expect(control.releases == (keyMode == 5 || keyMode == 7
                   ? std::vector<int>{0} : std::vector<int>{}),
               "changing preview lane order releases old touches without disrupting double play");
        handler.onFingerUp(43, heldFinger);
        expect(control.releases == std::vector<int>{0},
               "lifting a touch after remapping does not release a different lane");
      }
    }
  }
}

void verifyScratchLanePosition(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  for (const int keyMode : {4, 5, 6, 7, 8, 10, 14}) {
    SyntheticChartFixture fixture;
    fixture.chart->Meta.KeyMode = keyMode;
    const auto canonicalOrder = fixture.chart->Meta.GetTotalLaneIndices();
    Judge judge(fixture.chart->Meta.Rank);
    BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, true);
    auto config = presentationConfig(0);
    renderer.configure(config);
    renderer.onLanePressed(7, JudgeResult(PGreat, 0), kRenderMicros);
    auto previousRevision = renderer.touchLayoutRevision();
    for (const bool right : {true, false, true}) {
      config.scratchLaneOnRight = right;
      renderer.configure(config);
      const auto layout = renderer.touchLayout();
      auto expected = canonicalOrder;
      if (right && (keyMode == 5 || keyMode == 7)) {
        std::rotate(expected.begin(), expected.begin() + 1, expected.end());
      }
      expect(layout.lanes == expected && layout.laneCount == expected.size(),
             "scratch moves after single-play keys without changing double-play or scratchless order");
      if (renderer.lanePressedForTesting(7) !=
          (std::ranges::find(canonicalOrder, 7) != canonicalOrder.end()) ||
          renderer.lanePressedForTesting(0)) {
        std::cerr << "Held lane mismatch: mode " << keyMode << " right " << right
                  << " lane7 " << renderer.lanePressedForTesting(7)
                  << " lane0 " << renderer.lanePressedForTesting(0) << '\n';
      }
      expect(renderer.lanePressedForTesting(7) ==
                 (std::ranges::find(canonicalOrder, 7) != canonicalOrder.end()) &&
                 !renderer.lanePressedForTesting(0),
             "moving scratch preserves held input by raw chart lane identity");
      if (keyMode == 5 || keyMode == 7) {
        expect(layout.revision > previousRevision &&
                   layout.scratch[right ? layout.scratch.size() - 1 : 0],
               "touch layout publishes a new revision with scratch at the displayed edge");
      }
      previousRevision = layout.revision;
      if (keyMode != 7) continue;
      Recorder recorder;
      renderer.setCharacterizationRecorder(&recorder);
      rendering::UiBatchRenderer batch;
      batch.beginFrame();
      RenderContext context(batch);
      {
        RenderContext::UiBatchScope scope(context);
        // Sample at the scratch timing, while its visible lower half is above the judge line.
        renderer.render(context, 1'550'000, 1'550'000);
      }
      const auto scratch = std::ranges::find_if(recorder.submissions, [](const auto &submission) {
        return submission.kind == characterization::SubmissionKind::NormalNote && submission.lane == 7;
      });
      expect(scratch != recorder.submissions.end() &&
                 std::abs(scratch->rect.x - (right ? 7.0F : 0.0F)) < 0.001F,
             "scratch note rendering follows the same lane order as touch input");
      renderer.setCharacterizationRecorder(nullptr);
      bgfx::frame();
    }
  }
}

void verifyLegacyScratchlessTouchLayout(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  const auto profile = makeDefaultInputProfile();
  for (const int mode : {5, 7}) {
    const auto chart = settings_scene::makePreviewChart(-mode);
    Judge judge(chart->Meta.Rank);
    BMSRenderer renderer(chart.get(), judge.timingWindows, 500, true);
    PreviewRecordingControl control;
    RhythmInputHandler handler(&control, chart->Meta, registry, profile,
                                makeGameplayInputScopes(-mode));
    for (const bool hidden : {true, false, true, false}) {
      auto config = presentationConfig(0);
      config.hideEmptyScratchLane = hidden;
      config.scratchLaneOnRight = true;
      renderer.configure(config);
      handler.setPlayAreaWidth(config.playAreaWidth);
      const auto displayed = renderer.touchLayout().lanes;
      handler.setTouchLaneOrder(displayed);
      expect(displayed.size() == static_cast<std::size_t>(mode + !hidden),
             "legacy touch fixture toggles scratchless and full layouts");
      for (std::size_t index = 0; index < displayed.size(); ++index) {
        const float x = gameplay_geometry::playAreaLeft(config.playAreaWidth) +
            (float(index) + 0.5F) * config.playAreaWidth / displayed.size();
        const auto screen = rendering::game_camera.project({x, 0.0F, 0.0F});
        expect(handler.touchToLane({screen.x, screen.y, 0}) == displayed[index],
               "legacy hit testing uses the displayed count and supports restoring scratch");
      }
      // Malformed layouts must not replace a valid displayed layout.
      auto invalid = displayed;
      invalid.front() = 99;
      handler.setTouchLaneOrder(invalid);
      const float left = gameplay_geometry::playAreaLeft(config.playAreaWidth);
      const auto screen = rendering::game_camera.project(
          {left + config.playAreaWidth * 0.5F / displayed.size(), 0.0F, 0.0F});
      expect(handler.touchToLane({screen.x, screen.y, 0}) == displayed.front(),
             "legacy touch rejects lanes absent from the chart");
    }
  }
}

void verifyPreviewLaneCoverHandleDrag(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  const auto profile = makeDefaultInputProfile();
  for (const bool mouse : {false, true}) {
    const auto chart = settings_scene::makeCalibrationChart(7);
    Judge judge(chart->Meta.Rank);
    auto renderer = std::make_unique<BMSRenderer>(chart.get(), judge.timingWindows, 500, true);
    SettingsScene scene;
    scene.previewChart = chart.get();
    scene.previewRenderer = renderer.get();
    scene.previewPresentation = std::move(renderer);
    scene.calibrationActive = true;
    PreviewRecordingControl control;
    RhythmInputHandler handler(&control, chart->Meta, registry, profile, makeGameplayInputScopes(7));
    if (mouse) scene.previewInputHandler = &handler;
    scene.context.settings.presentation().laneCoverEnabled = true;
    scene.context.settings.presentation().noteStartPositionPercent = 30;
    built_in_notes::SharedModeStyles styles;
    judgement_indicator::SharedColorization colors;
    scene.previewRenderer->configure(previewPresentationConfiguration(
        scene.context.settings, *chart, 7, styles, colors));
    Recorder recorder;
    scene.previewRenderer->setCharacterizationRecorder(&recorder);
    RenderContext context;
    scene.previewRenderer->render(context, 1'000'000, 1'000'000);
    const auto &frame = recorder.frames.back();
    const float centerX = frame.laneCoverHandle.x + frame.laneCoverHandle.width * 0.5F;
    const auto handle = rendering::game_camera.project({centerX,
        frame.laneCoverHandle.y + frame.laneCoverHandle.height * 0.5F, 0});
    const auto destination = rendering::game_camera.project({centerX,
        frame.judgeY + (frame.upperBound - frame.judgeY) * 0.5F, 0});
    const auto send = [&](int phase, const bx::Vec3 &point) {
      SDL_Event event{};
      if (mouse) {
        event.type = phase == 0 ? SDL_EVENT_MOUSE_BUTTON_DOWN
            : phase == 1 ? SDL_EVENT_MOUSE_MOTION : SDL_EVENT_MOUSE_BUTTON_UP;
        if (phase == 1) {
          event.motion.x = point.x / rendering::widthScale;
          event.motion.y = point.y / rendering::heightScale;
        } else {
          event.button.button = SDL_BUTTON_LEFT;
          event.button.x = point.x / rendering::widthScale;
          event.button.y = point.y / rendering::heightScale;
        }
      } else {
        event.type = phase == 0 ? SDL_EVENT_FINGER_DOWN
            : phase == 1 ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_FINGER_UP;
        event.tfinger.fingerID = 42;
        event.tfinger.x = point.x / rendering::render_width;
        event.tfinger.y = point.y / rendering::render_height;
      }
      scene.forwardPreviewInputEvent(event);
    };
    send(0, handle);
    send(1, destination);
    expect(scene.context.settings.presentation().noteStartPositionPercent != 30,
           "preview cover handle moves with mouse and touch even without a note input handler");
    expect(scene.settingsCommits == 0, "cover drag does not save settings on every motion");
    send(2, destination);
    expect(scene.settingsCommits == 1 && !scene.previewLaneCoverFinger,
           "cover drag persists once on release and clears pointer capture");
    expect(control.presses.empty() && control.releases.empty(),
           "cover drag never reaches gameplay note input");
    scene.context.settings.presentation().noteStartPositionPercent = 30;
    scene.previewRenderer->setNoteStartPositionPercent(30);
    send(0, handle);
    send(1, destination);
    scene.cancelPreviewLaneCoverDrag();
    const auto cancelledAt = scene.context.settings.presentation().noteStartPositionPercent;
    send(1, handle);
    expect(!scene.previewLaneCoverFinger && scene.settingsCommits == 2 &&
               scene.context.settings.presentation().noteStartPositionPercent == cancelledAt,
           "focus/rebuild cancellation saves the last position and stops further dragging");
    scene.previewRenderer->setCharacterizationRecorder(nullptr);
    bgfx::frame();
  }
}

void verifyPreviewKeyModeTouchRouting(const RenderTarget &target) {
  struct CountedRenderer : BMSRenderer {
    using BMSRenderer::BMSRenderer;
    mutable int layouts = 0;
    gameplay::RealtimeTouchLayout touchLayout() const override {
      ++layouts;
      return BMSRenderer::touchLayout();
    }
  };
  configureGeometryAndViews(target.framebuffer);
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  const auto profile = makeDefaultInputProfile();
  for (const auto mode : settings_scene::kPreviewKeyModes) {
    const auto chart = settings_scene::makeCalibrationChart(mode);
    Judge judge(chart->Meta.Rank);
    auto renderer = std::make_unique<CountedRenderer>(chart.get(), judge.timingWindows, 500, true);
    auto *counter = renderer.get();
    AppSettings settings;
    built_in_notes::SharedModeStyles styles;
    judgement_indicator::SharedColorization colors;
    auto config = previewPresentationConfiguration(settings, *chart, mode, styles, colors);
    renderer->configure(config);
    PreviewRecordingControl control;
    RhythmInputHandler handler(&control, chart->Meta, registry, profile,
                                makeGameplayInputScopes(mode));
    SettingsScene scene;
    scene.previewChart = chart.get();
    scene.previewRenderer = renderer.get();
    scene.previewPresentation = std::move(renderer);
    scene.previewKeyMode = mode;
    scene.previewInputHandler = &handler;
    const int initial = counter->layouts;
    scene.syncPreviewInputLayout();
    scene.syncPreviewTouchLayout();
    scene.syncPreviewInputLayout();
    expect(counter->layouts == initial + 1, "unchanged lanes share one touch layout");
    const auto layout = scene.previewPresentation->touchLayout();
    expect(scene.previewTouchRouter != nullptr && layout.lanes.size() ==
               static_cast<std::size_t>(mode < 0 ? -mode : chart->Meta.GetTotalLaneCount()),
           "preview routes the displayed lane count for each key mode");
    if (!scene.previewTouchRouter) continue;
    for (std::size_t index = 0; index < layout.lanes.size(); ++index) {
      const float fraction = (static_cast<float>(index) + 0.5f) / layout.lanes.size();
      const float leftX = (layout.bottomLeft.x + layout.topLeft.x) * 0.5f;
      const float rightX = (layout.bottomRight.x + layout.topRight.x) * 0.5f;
      const float leftY = (layout.bottomLeft.y + layout.topLeft.y) * 0.5f;
      const float rightY = (layout.bottomRight.y + layout.topRight.y) * 0.5f;
      const gameplay::RealtimeTouchSample down{
          .fingerId = static_cast<std::int64_t>(index), .phase = gameplay::RealtimeTouchPhase::Down,
          .normalizedX = leftX + (rightX - leftX) * fraction,
          .normalizedY = leftY + (rightY - leftY) * fraction, .steadyTimestampMicros = 100'000};
      expect(scene.previewTouchRouter->consume(down), "preview touch press is accepted");
      if (layout.scratch[index]) {
        const auto presses = control.presses.size();
        const auto releases = control.releases.size();
        auto move = down;
        move.phase = gameplay::RealtimeTouchPhase::Move;
        move.normalizedY -= 0.03F;
        move.steadyTimestampMicros += 10'000;
        expect(scene.previewTouchRouter->consume(move), "preview scratch starts clockwise");
        move.normalizedY += 0.06F;
        move.steadyTimestampMicros += 10'000;
        expect(scene.previewTouchRouter->consume(move), "preview scratch reverses counterclockwise");
        move.normalizedY -= 0.06F;
        move.steadyTimestampMicros += 10'000;
        expect(scene.previewTouchRouter->consume(move), "preview scratch reverses clockwise again");
        expect(control.presses.size() == presses + 3 && control.releases.size() == releases + 2 &&
                   control.backSpins[releases] && control.backSpins[releases + 1],
               "each preview scratch reversal releases with backspin and presses the new direction");
      }
      expect(!control.presses.empty() && control.presses.back() == layout.lanes[index],
             "preview touch reaches the displayed raw lane, including scratchless and DP modes");
      auto up = down;
      up.phase = gameplay::RealtimeTouchPhase::Up;
      up.steadyTimestampMicros = 200'000;
      expect(scene.previewTouchRouter->consume(up), "preview touch release is accepted");
      expect(!control.releases.empty() && control.releases.back() == layout.lanes[index],
             "preview release clears the same displayed lane");
    }
    if (mode == -5 || mode == -7) {
      settings.setActivePresentationOrientation(AppSettings::PresentationOrientation::Portrait);
      settings.presentation().hideEmptyScratchLane5K = false;
      settings.presentation().hideEmptyScratchLane7K = false;
      scene.previewPresentation->configure(
          previewPresentationConfiguration(settings, *chart, mode, styles, colors));
      const int before = counter->layouts;
      scene.syncPreviewInputLayout();
      scene.syncPreviewTouchLayout();
      expect(counter->layouts == before + 1 &&
                 scene.previewPresentation->touchLayout().lanes.size() == static_cast<std::size_t>(1 - mode),
             "the first refresh after rotation restores a visible empty scratch exactly once");
    }
  }
}

void verifyPreviewScratchUsesLiveHoldState(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  const auto chart = settings_scene::makePreviewChart(7);
  const auto model = buildPlayfieldChartVisualModel(*chart, 0);
  PlayfieldVisualStateStore store(model);
  Judge judge(chart->Meta.Rank);
  auto renderer = std::make_unique<BMSRenderer>(chart.get(), judge.timingWindows, 500, true);
  renderer->configure(presentationConfig(0));
  SettingsScene scene;
  scene.previewChart = chart.get();
  scene.previewRenderer = renderer.get();
  scene.previewVisualStateStore = &store;
  scene.previewChartVisualModel = &model;
  scene.previewPresentation = std::move(renderer);
  scene.resetPreviewHudSample();
  scene.previewElapsedMicros = 3'500'000;
  auto *pressed = scene.pressLane(7, 0);
  expect(pressed && pressed->Timeline->Timing == 3'500'000,
         "the first hold after invisible samples maps to its gameplay source");
  scene.capturePreviewVisualState();
  const auto held = *scene.previewCapturedVisualState;
  expect(std::ranges::any_of(held.noteStates(), &NotePresentationState::longActive),
         "live hold state is visible");
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  PreviewRecordingControl control;
  RhythmInputHandler handler(&control, chart->Meta, registry, makeDefaultInputProfile(),
                              makeGameplayInputScopes(7));
  scene.previewInputHandler = &handler;
  scene.syncPreviewTouchLayout();
  const auto layout = scene.previewPresentation->touchLayout();
  const auto index = std::ranges::find(layout.lanes, 7) - layout.lanes.begin();
  const float fraction = (index + 0.5F) / layout.lanes.size();
  const float leftX = (layout.bottomLeft.x + layout.topLeft.x) * 0.5F;
  const float rightX = (layout.bottomRight.x + layout.topRight.x) * 0.5F;
  gameplay::RealtimeTouchSample sample{
      .fingerId = 1, .phase = gameplay::RealtimeTouchPhase::Down,
      .normalizedX = leftX + (rightX - leftX) * fraction,
      .normalizedY = (layout.bottomLeft.y + layout.topLeft.y) * 0.5F,
      .steadyTimestampMicros = 3'500'000};
  expect(scene.previewTouchRouter->consume(sample), "held scratch accepts touch");
  sample.phase = gameplay::RealtimeTouchPhase::Move;
  sample.normalizedY -= 0.03F;
  expect(scene.previewTouchRouter->consume(sample), "held scratch begins flick");
  sample.normalizedY += 0.005F;
  expect(scene.previewTouchRouter->consume(sample) && control.releases.empty(),
         "live simulation hold suppresses small reverse jitter despite immutable parser state");
  sample.normalizedY += 0.02F;
  expect(scene.previewTouchRouter->consume(sample) && control.releases.size() == 1 &&
             control.backSpins.back(), "held scratch accepts a deliberate backspin");
  scene.previewElapsedMicros = 5'500'000;
  scene.releaseLane(7, 0, false);
  scene.capturePreviewVisualState();
  expect(std::ranges::none_of(scene.previewCapturedVisualState->noteStates(),
                              &NotePresentationState::longActive) &&
             std::ranges::any_of(held.noteStates(), &NotePresentationState::longActive),
         "releasing the long note leaves the earlier frame unchanged");
}

void verifyPreviewNotesMoveThroughoutOpening() {
  for (const int mode : settings_scene::kPreviewKeyModes) {
    const auto chart = settings_scene::makePreviewChart(mode);
    const auto model = buildPlayfieldChartVisualModel(*chart, 0);
    PlayfieldProjection projection;
    PlayfieldVisualState state;
    const PlayfieldProjectionRequest request{
        .visibleScrollAfter = 20.0,
        .builtInTraversal = BuiltInRendererTraversal{
            .judgeY = 0.0F, .upperBound = 20.0F, .rxhs = 1.0F,
            .hispeed = 1.0F, .noteVisibleUpperBound = 20.0F}};
    state.clock.visualTimeMicros = 250'000;
    const auto before = projection.project(model, state, request);
    state.clock.visualTimeMicros = 750'000;
    const auto after = projection.project(model, state, request);
    const auto skinBefore = adaptPlayfieldProjectionForSkin(before);
    const auto skinAfter = adaptPlayfieldProjectionForSkin(after);
    auto visibleRequest = request;
    visibleRequest.includeInvisibleNotes = true;
    const auto visible = projection.project(model, state, visibleRequest);
    const auto invisible = [](const auto &note) { return note.source == ChartVisualNoteSource::Invisible; };
    expect(std::ranges::none_of(after.notes, invisible) &&
               std::ranges::any_of(visible.notes, invisible) &&
               visible.notes.size() == after.notes.size() + std::ranges::count_if(visible.notes, invisible),
           "showing invisible styles adds only visual notes in every preview mode");
    expect(skinBefore.notes.size() > 2 &&
               skinBefore.notes.size() == skinAfter.notes.size() &&
               !skinBefore.longNotes.empty() &&
               skinBefore.longNotes.size() == skinAfter.longNotes.size() &&
               before.builtInPlan.entries.size() == after.builtInPlan.entries.size(),
           "the opening retains every sample note before its judgement time");
    for (std::size_t i = 0; i < std::min(skinBefore.notes.size(), skinAfter.notes.size()); ++i)
      expect(std::abs(skinBefore.notes[i].authoredYDisplacement -
                      skinAfter.notes[i].authoredYDisplacement - 0.25) < 0.00001,
             "every custom-skin note moves during the empty opening");
    for (std::size_t i = 0; i < std::min(skinBefore.longNotes.size(), skinAfter.longNotes.size()); ++i) {
      expect(std::abs(skinBefore.longNotes[i].headAuthoredYDisplacement -
                      skinAfter.longNotes[i].headAuthoredYDisplacement - 0.25) < 0.00001 &&
                 std::abs(skinBefore.longNotes[i].tailAuthoredYDisplacement -
                          skinAfter.longNotes[i].tailAuthoredYDisplacement - 0.25) < 0.00001,
             "both long-note endpoints move together during the empty opening");
    }
    for (std::size_t i = 0; i < std::min(before.builtInPlan.entries.size(), after.builtInPlan.entries.size()); ++i)
      expect(std::abs(before.builtInPlan.entries[i].renderY -
                      after.builtInPlan.entries[i].renderY - 0.25F) < 0.00001F,
             "every built-in note moves during the empty opening");
  }
}

void verifyPreviewScoreUsesRealJudgements() {
  const auto chart = settings_scene::makePreviewChart(7);
  const auto model = buildPlayfieldChartVisualModel(*chart, 0);
  expect(model.text.artist == "AsoBMaShow" &&
             model.text.subartist == "AsoBMaShow Preview" &&
             model.text.subtitle == "Sample Chart" &&
             model.text.genre == "PRACTICE" && model.staticMetadata.playLevel == 5 &&
             model.staticMetadata.difficulty == 2,
         "the sample chart publishes artist credits, genre, and level to skins");
  PlayfieldVisualStateStore store(model);
  Judge judge(chart->Meta.Rank);
  BMSRenderer renderer(chart.get(), judge.timingWindows, 500, true);
  SettingsScene scene;
  scene.previewChart = chart.get();
  scene.previewRenderer = &renderer;
  scene.previewVisualStateStore = &store;
  scene.previewPresentationEvents =
      std::make_unique<PlayfieldPresentationEventFanout>(store, renderer);
  scene.resetPreviewHudSample();
  const auto initialState = store.capture({.serial = 1});
  expect(initialState.authority.currentGauge == 74.0F &&
             initialState.authority.gaugeRules.compiled &&
             initialState.authority.gaugeRules.gauges[
                 gaugeTypeIndex(initialState.authority.gaugeType)].maximum == 100.0F,
         "preview starts with a supported nonempty custom-skin gauge");
  expect(scene.previewScore == 0 && scene.previewPassedNotes == 0 &&
             scene.previewCombo == 0 && scene.previewMaximumCombo == 0,
         "a fresh preview has no invented score or completed notes");
  for (const auto [lane, time] : {std::pair{0, 1'500'000LL},
                                  std::pair{2, 1'540'000LL},
                                  std::pair{4, 1'600'000LL}}) {
    scene.previewElapsedMicros = time;
    scene.pressLane(lane, 0);
    scene.releaseLane(lane, 0);
  }
  scene.previewElapsedMicros = 2'800'000;
  scene.advancePreviewSimulation();
  const auto state = store.capture({.serial = 1});
  expect(scene.previewScore == 3 && scene.previewPassedNotes == 8 &&
             scene.previewJudgeCount.at(Poor) == 5 && scene.previewCombo == 0 &&
             state.authority.pacemakerStatus.currentScore == 3 &&
             state.authority.pacemakerStatus.playedNotes == 8,
         "preview scores real chord inputs and breaks combo for the unplayed lanes");
  scene.resetPreviewHudSample();
  expect(scene.previewScore == 0 && scene.previewPassedNotes == 0 &&
             scene.previewJudgeCount.at(PGreat) == 0 &&
             scene.previewJudgeFastSlowCount.empty(),
         "restarting clears preview score, note progression, and timing counters");
}

void verifyCalibrationUsesJudgedTargets() {
  for (const bool display : {false, true}) {
    for (const int visualOffset : {-80, 70}) {
      for (const auto priority : {AppSettings::NotePriorityMode::Lowest,
                                 AppSettings::NotePriorityMode::Duration}) {
        const auto chart = settings_scene::makeCalibrationChart(7, {.lane = 1, .subdivision = 32});
        Judge judge(chart->Meta.Rank);
        BMSRenderer renderer(chart.get(), judge.timingWindows, 500, true);
        SettingsScene scene;
        scene.previewChart = chart.get();
        scene.previewRenderer = &renderer;
        scene.calibrationActive = true;
        scene.calibrationDisplay = display;
        scene.calibrationAudioOffsetMs = -30;
        scene.calibrationVisualOffsetMs = visualOffset;
        scene.context.settings.notesDisplayTimingMilliseconds = 10;
        scene.context.settings.notePriorityMode = priority;
        scene.resetPreviewHudSample();
        const auto noteTime = settings_scene::calibrationTiming().firstNoteMicros;
        scene.previewElapsedMicros = noteTime - 400'000;
        scene.pressLane(1, 0);
        scene.releaseLane(1, 0);
        expect(scene.calibrationTaps.empty(), "a KPOOR/fallback sound does not create a calibration sample");
        scene.previewElapsedMicros = noteTime + 40'000;
        const auto raw = scene.previewElapsedMicros - scene.calibrationAudioOffsetMs * 1000LL;
        scene.pressLane(2, 0);
        scene.releaseLane(2, 0);
        expect(scene.calibrationTaps.empty(), "an empty lane cannot create a calibration sample");
        scene.pressLane(1, 0);
        const auto target = priority == AppSettings::NotePriorityMode::Lowest ? noteTime : noteTime + 62'500;
        expect(scene.calibrationTaps.size() == 1 && scene.calibrationTaps.front() == std::pair{raw, target},
               "calibration follows the configured judging priority and preserves raw time in both modes");
        scene.pressLane(1, 0);
        expect(scene.calibrationTaps.size() == 1,
               "an already-held lane cannot create another calibration sample");
        scene.releaseLane(1, 0);
        expect(scene.previewSimulation->replayEvents().back().songTimeMicros == scene.previewElapsedMicros,
               "display offset does not change the release judgement clock");
      }
    }
  }
}

void verifyCalibrationOffsetOnlyMovesNotes(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  for (const bool display : {false, true}) {
    for (const int offset : {-80, 0, 70}) {
      const auto chart = settings_scene::makeCalibrationChart(7, {.lane = 1});
      const auto model = buildPlayfieldChartVisualModel(*chart, 0);
      PlayfieldVisualStateStore store(model);
      Judge judge(chart->Meta.Rank);
      SettingsScene scene;
      scene.previewPresentation = std::make_unique<BMSRenderer>(chart.get(), judge.timingWindows, 500, true);
      auto &renderer = static_cast<BMSRenderer &>(*scene.previewPresentation);
      scene.previewChart = chart.get();
      scene.previewRenderer = &renderer;
      scene.previewChartVisualModel = &model;
      scene.previewVisualStateStore = &store;
      scene.previewProjection = std::make_unique<PlayfieldProjection>();
      scene.previewPresentationEvents = std::make_unique<PlayfieldPresentationEventFanout>(store, renderer);
      scene.calibrationActive = true;
      scene.calibrationDisplay = display;
      scene.calibrationVisualOffsetMs = offset;
      scene.context.settings.notesDisplayTimingMilliseconds = 10;
      scene.resetPreviewHudSample();
      const auto inputTime = settings_scene::calibrationTiming().firstNoteMicros + 40'000;
      scene.previewElapsedMicros = inputTime;
      scene.pressLane(1, 0);
      scene.previewElapsedMicros += 80'000;
      const auto verifyEffects = [&] {
        scene.capturePreviewVisualState();
        const auto &state = *scene.previewCapturedVisualState;
        expect(state.clock.visualTimeMicros == scene.previewElapsedMicros &&
                   state.lastJudgeVisualMicros == inputTime &&
                   state.judgementIndicatorSampleCount == 1 &&
                   state.judgementIndicatorSamples[0].visualTimeMicros == inputTime &&
                   state.lastJudge.Diff == 40'000,
               "display offset preserves judgement effect age and measured timing");
        const auto lane = std::ranges::find_if(state.lanes, [](const auto &value) {
          return value.keybomb.judgement != None;
        });
        expect(lane != state.lanes.end() && lane->pressMicros == inputTime &&
                   lane->keybomb.timeMicros == inputTime &&
                   state.clock.visualTimeMicros - lane->keybomb.timeMicros == 80'000,
               "keybombs and lane beams use the input clock independently of display offset");
        const auto projection = scene.projectPreviewFrame();
        const auto noteTime = scene.previewElapsedMicros - scene.calibrationVisualOffsetMs * 1000LL + 10'000;
        expect(std::abs(projection.currentScrollPosition - noteTime / 2'000'000.0) < 1e-9,
               "the display offset and note timing still move the projected notes");
      };
      verifyEffects();
      scene.calibrationVisualOffsetMs += 100;
      verifyEffects();
      scene.releaseLane(1, 0);
      scene.calibrationVisualOffsetMs = offset;
      const auto measureTime = settings_scene::calibrationTiming().firstNoteMicros;
      for (const auto relative : {-40'000LL, 0LL, 1LL}) {
        scene.previewElapsedMicros = measureTime + offset * 1000LL - 10'000 + relative;
        scene.capturePreviewVisualState();
        const auto projection = scene.projectPreviewFrame();
        Recorder recorder;
        renderer.setCharacterizationRecorder(&recorder);
        RenderContext renderContext;
        renderer.render(renderContext, *scene.previewCapturedVisualState, projection);
        const auto line = std::ranges::find_if(recorder.submissions, [&](const auto &submission) {
          return submission.kind == characterization::SubmissionKind::MeasureLine &&
                 submission.timelineMicros == measureTime;
        });
        expect((line != recorder.submissions.end()) == (relative <= 0),
               "measure lines disappear only after crossing the drawn judgement line");
        renderer.setCharacterizationRecorder(nullptr);
        bgfx::frame();
      }
    }
  }
}

void verifyCalibrationFeedbackVisibility(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  for (const bool effectsEnabled : {false, true}) {
    const auto chart = settings_scene::makeCalibrationChart(7, {.lane = 1});
    const auto model = buildPlayfieldChartVisualModel(*chart, 0);
    PlayfieldVisualStateStore store(model);
    Judge judge(chart->Meta.Rank);
    SettingsScene scene;
    scene.previewPresentation = std::make_unique<BMSRenderer>(chart.get(), judge.timingWindows, 500, true);
    auto &renderer = static_cast<BMSRenderer &>(*scene.previewPresentation);
    scene.previewChart = chart.get();
    scene.previewRenderer = &renderer;
    scene.previewChartVisualModel = &model;
    scene.previewVisualStateStore = &store;
    scene.previewProjection = std::make_unique<PlayfieldProjection>();
    scene.previewPresentationEvents = std::make_unique<PlayfieldPresentationEventFanout>(store, renderer);
    scene.calibrationActive = true;
    scene.resetPreviewHudSample();
    auto config = presentationConfig(0);
    config.fastSlowCriteria = AppSettings::JudgementTimingDisplayCriteria::PGreatOrBelow;
    config.millisecondsCriteria = AppSettings::JudgementTimingDisplayCriteria::PGreatOrBelow;
    config.laneBeamsEnabled = effectsEnabled;
    config.keybombs[PGreat].visible = effectsEnabled;
    store.setConfiguration(config);
    const auto inputTime = settings_scene::calibrationTiming().firstNoteMicros + 40'000;
    scene.previewElapsedMicros = inputTime;
    scene.pressLane(1, 0);
    scene.pressLane(2, 0); // Empty presses still get neutral input effects.
    const auto actual = store.capture({});
    expect(actual.lastJudge.judgement != None && actual.lastJudge.judgement != PGreat &&
               actual.lastJudge.Diff == 40'000 && scene.calibrationTaps.size() == 1,
           "feedback visibility retains the real non-PGREAT calibration input");
    for (const bool hidden : {false, true, false}) {
      scene.calibrationFeedbackHidden = hidden;
      scene.capturePreviewVisualState();
      const auto &state = *scene.previewCapturedVisualState;
      const auto neutralPresses = std::ranges::count_if(state.lanes, [&](const auto &lane) {
        return lane.pressMicros == inputTime && lane.keybomb.timeMicros == inputTime &&
               lane.keybomb.judgement == PGreat && lane.lastPressedJudge.judgement == PGreat &&
               lane.lastPressedJudge.Diff == 0 && lane.beatorajaJudgeValue == 1;
      });
      expect(hidden ? (state.lastJudge.judgement == None &&
                         state.lastJudgeVisualMicros == kPlayfieldTimestampOff &&
                         state.judgementIndicatorSampleCount == 0 && neutralPresses == 2)
                    : (state.lastJudge.judgement == actual.lastJudge.judgement &&
                         state.lastJudge.Diff == 40'000 && state.judgementIndicatorSampleCount == 1),
             "the captured frame hides grading and uses PGREAT effects without changing stored results");
      expect(state.configuration.laneBeamsEnabled == effectsEnabled &&
                 state.configuration.keybombs[PGreat].visible == effectsEnabled,
             "hiding feedback never enables disabled lane beams or keybombs");
      RenderContext context;
      renderer.render(context, state, scene.projectPreviewFrame());
      const auto views = renderer.judgementFeedbackTextViewsForTesting();
      expect(views[0]->getVisible() == !hidden && views[1]->getVisible() == !hidden &&
                 views[2]->getVisible() == !hidden,
             "judgement, FAST/SLOW and milliseconds hide immediately and restore when unchecked");
      const auto retained = store.capture({});
      expect(retained.lastJudge.judgement == actual.lastJudge.judgement &&
                 retained.lastJudge.Diff == 40'000 && scene.calibrationTaps.size() == 1,
             "presentation masking leaves real judgements and calibration samples untouched");
      bgfx::frame();
    }
  }
}

void verifyDenseCalibrationHasChartSizedJudgementBuffers() {
  const auto chart = settings_scene::makeCalibrationChart(48,
      {.pattern = settings_scene::CalibrationPattern::Denim, .subdivision = 32});
  Judge judge(chart->Meta.Rank);
  BMSRenderer renderer(chart.get(), judge.timingWindows, 500, true);
  SettingsScene scene;
  scene.previewChart = chart.get();
  scene.previewRenderer = &renderer;
  scene.calibrationActive = true;
  const auto model = buildPlayfieldChartVisualModel(*chart, 0);
  PlayfieldVisualStateStore store(model);
  scene.previewChartVisualModel = &model;
  scene.previewVisualStateStore = &store;
  scene.resetPreviewHudSample();
  scene.capturePreviewVisualState();
  const auto initial = scene.previewCapturedVisualState->noteSnapshot;
  scene.capturePreviewVisualState();
  expect(initial && initial->size() == 12'288 && scene.previewCapturedVisualState->notes.empty() &&
             scene.previewCapturedVisualState->noteSnapshot == initial,
         "an idle dense frame borrows its unchanged note buffer");
  expect(chart->Meta.TotalNotes > 4096, "dense calibration crosses the default buffer capacity");
  const auto afterMissWindows = chart->Meta.TotalLength + 1'000'000;
  const auto result = scene.previewSimulation->advanceTo(afterMissWindows, afterMissWindows);
  expect(result.transactions.size() == chart->Meta.TotalNotes &&
             scene.previewSimulation->scoreState().stagePassedNotes == chart->Meta.TotalNotes,
         "every dense calibration note is judged even in a single catch-up update");
  expect(!scene.previewSimulation->scoreState().gaugeHistoryOverflowed() &&
             scene.previewSimulation->replayEvents().size() == chart->Meta.TotalNotes,
         "calibration retains complete gauge and judgement history past 4096 events");
  scene.capturePreviewVisualState();
  const auto resolved = scene.previewCapturedVisualState->noteSnapshot;
  expect(resolved != initial && !initial->front().dead &&
             std::ranges::all_of(*resolved, [](const auto &note) { return note.judged || note.dead; }),
         "overflow of the change journal catches up without mutating a retained frame");
  scene.resetPreviewHudSample();
  scene.capturePreviewVisualState();
  expect(std::ranges::none_of(scene.previewCapturedVisualState->noteStates(),
             [](const auto &note) { return note.judged || note.dead; }),
         "a loop restarts the note revision even when the old captured frame survives");
}

void verifyPreviewInputTimingSamples() {
  for (const bool classic : {true, false}) {
    for (const bool miss : {false, true}) {
      bms_parser::Chart chart;
      chart.Meta.KeyMode = 7;
      chart.Meta.Rank = 3;
      chart.Meta.TotalNotes = classic ? 1 : 2;
      auto *measure = new bms_parser::Measure;
      chart.Measures.push_back(measure);
      auto *headTime = new bms_parser::TimeLine(8, false);
      auto *tailTime = new bms_parser::TimeLine(8, false);
      headTime->Timing = 1'000'000;
      tailTime->Timing = 2'000'000;
      headTime->Bpm = tailTime->Bpm = 120;
      measure->TimeLines = {headTime, tailTime};
      const auto type = classic ? bms_parser::LongNoteType::LongNote
                                : bms_parser::LongNoteType::ChargeNote;
      auto *head = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
      auto *tail = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
      head->Tail = tail;
      tail->Head = head;
      headTime->SetNote(1, head);
      tailTime->SetNote(1, tail);
      const auto model = buildPlayfieldChartVisualModel(chart, 0);
      PlayfieldVisualStateStore store(model);
      Judge judge(chart.Meta.Rank);
      BMSRenderer renderer(&chart, judge.timingWindows, 500, true);
      SettingsScene scene;
      scene.previewChart = &chart;
      scene.previewRenderer = &renderer;
      scene.previewVisualStateStore = &store;
      scene.previewPresentationEvents =
          std::make_unique<PlayfieldPresentationEventFanout>(store, renderer);
      scene.resetPreviewHudSample();
      if (miss) {
        scene.previewElapsedMicros = 2'300'000;
        scene.advancePreviewSimulation();
        expect(store.capture({}).judgementIndicatorSampleCount == 0 &&
                   renderer.judgementIndicatorSampleCountForTesting() == 0,
               "automatic preview misses do not invent input timing");
        continue;
      }
      const auto before = store.capture({});
      expect(before.judgementIndicatorSampleCount == 0,
             "the synthetic preview HUD sample does not enter timing history");
      scene.previewElapsedMicros = 1'020'000;
      scene.pressLane(1, 0);
      const auto pressed = store.capture({});
      expect(pressed.judgementIndicatorSampleCount == 1 &&
                 pressed.judgementIndicatorSamples[0].judge.Diff == 20'000 &&
                 renderer.judgementIndicatorSampleCountForTesting() == 1,
             "preview records long-note head input timing immediately");
      expect(!classic || (pressed.lastJudge.Diff == before.lastJudge.Diff &&
                          pressed.combo == before.combo && pressed.score == before.score),
             "classic preview heads do not replace the score HUD");
      scene.previewElapsedMicros = 1'990'000;
      scene.releaseLane(1, 0);
      const auto released = store.capture({});
      expect(released.judgementIndicatorSampleCount == (classic ? 1U : 2U) &&
                 renderer.judgementIndicatorSampleCountForTesting() == (classic ? 1U : 2U) &&
                 released.score > before.score &&
                 (classic || released.judgementIndicatorSamples[1].judge.Diff == -10'000),
             "preview samples charge release timing without duplicating classic heads");
    }
  }
}

void verifyPreviewPause() {
  const auto chart = settings_scene::makePreviewChart(7);
  const auto model = buildPlayfieldChartVisualModel(*chart, 0);
  PlayfieldVisualStateStore store(model);
  Judge judge(chart->Meta.Rank);
  BMSRenderer renderer(chart.get(), judge.timingWindows, 500, true);
  SettingsScene scene;
  scene.previewChart = chart.get();
  scene.previewRenderer = &renderer;
  scene.previewVisualStateStore = &store;
  scene.previewChartVisualModel = &model;
  scene.previewPresentationEvents =
      std::make_unique<PlayfieldPresentationEventFanout>(store, renderer);
  scene.previewAutoPlay = true;
  scene.resetPreviewHudSample();
  scene.advancePreviewPlayback(1.0F);
  scene.capturePreviewVisualState();
  const auto serial = scene.previewFrameSerial;
  scene.previewPaused = true;
  scene.advancePreviewPlayback(40.0F);
  expect(scene.previewElapsedMicros == 1'000'000 && scene.previewPassedNotes == 0 &&
             scene.previewAutoPlayNextEvent == 0 && scene.previewRestartCount == 0,
         "pausing freezes chart time, autoplay, and looping even across a long pause");
  auto config = presentationConfig(0);
  config.builtInJudgeLine.color = 0x123456;
  config.builtInJudgeLine.heightPercent = 250;
  store.setConfiguration(config);
  renderer.configure(config);
  scene.capturePreviewVisualState();
  expect(scene.previewFrameSerial > serial &&
             scene.previewCapturedVisualState->configuration.builtInJudgeLine == config.builtInJudgeLine,
         "paused frames still capture live appearance changes without advancing chart time");
  scene.calibrationActive = true;
  scene.calibrationVisualOffsetMs = 80;
  scene.capturePreviewVisualState();
  expect(scene.previewCapturedVisualState->clock.gameplayTimeMicros == 1'000'000 &&
             scene.previewCapturedVisualState->clock.visualTimeMicros == 1'000'000,
         "display calibration leaves effect and judgement clocks unchanged");
  scene.calibrationActive = false;
  scene.previewPaused = false;
  scene.advancePreviewPlayback(0.5F);
  expect(scene.previewElapsedMicros == 1'500'000 && scene.previewPassedNotes == 8 &&
             scene.previewRestartCount == 0,
         "resuming continues from the paused time and hits the next chord without catching up");
  scene.previewPaused = true;
  scene.previewElapsedMicros = kPreviewLoopMicros;
  scene.advancePreviewPlayback(1.0F);
  expect(scene.previewRestartCount == 0 && scene.previewElapsedMicros == kPreviewLoopMicros,
         "pause preserves the final chart frame instead of restarting the loop");
  scene.previewPaused = false;
  scene.advancePreviewPlayback(0.0F);
  expect(scene.previewRestartCount == 1,
         "resuming at the end restores the normal preview loop");
}

void verifyPreviewAutoPlay() {
  for (const int mode : settings_scene::kPreviewKeyModes) {
    const auto chart = settings_scene::makePreviewChart(mode);
    const auto model = buildPlayfieldChartVisualModel(*chart, 0);
    Judge judge(chart->Meta.Rank);
    BMSRenderer renderer(chart.get(), judge.timingWindows, 500, true);
    PlayfieldVisualStateStore store(model);
    SettingsScene scene;
    scene.previewChart = chart.get();
    scene.previewRenderer = &renderer;
    scene.previewVisualStateStore = &store;
    scene.previewPresentationEvents =
        std::make_unique<PlayfieldPresentationEventFanout>(store, renderer);
    scene.previewAutoPlay = true;
    scene.resetPreviewHudSample();
    // A slow frame still dispatches inputs at their scheduled chart times.
    scene.previewElapsedMicros = 33'000'000;
    scene.advancePreviewSimulation();
    expect(scene.previewPassedNotes == chart->Meta.TotalNotes &&
               scene.previewJudgeCount.at(PGreat) == chart->Meta.TotalNotes &&
               scene.previewCombo == chart->Meta.TotalNotes &&
               scene.previewScore == 2 * chart->Meta.TotalNotes,
           "accurate preview autoplay hits every normal note and long-note pair");
    expect(std::ranges::none_of(scene.previewSimulation->replayEvents(), [](const auto &event) {
      return event.action == gameplay::GameplayReplayAction::Mine;
    }), "accurate autoplay avoids the sample landmines");

    scene.previewRandomTiming = true;
    scene.previewAutoPlayRandom.seed(42);
    scene.resetPreviewHudSample();
    scene.advancePreviewSimulation();
    expect(scene.previewPassedNotes == chart->Meta.TotalNotes &&
               scene.previewJudgeCount.at(Poor) > 0 &&
               scene.previewJudgeCount.at(PGreat) > 0 &&
               scene.previewJudgeCount.at(Great) > 0 &&
               scene.previewJudgeCount.at(Good) > 0 &&
               scene.previewJudgeCount.at(Bad) > 0 &&
               scene.previewScore < 2 * chart->Meta.TotalNotes,
           "random preview autoplay produces varied real judgements and misses");
    const auto coarseCounts = scene.previewJudgeCount;
    const auto coarseScore = scene.previewScore;
    scene.previewAutoPlayRandom.seed(42);
    scene.resetPreviewHudSample();
    for (long long time = 0; time <= 33'000'000; time += 10'000) {
      scene.previewElapsedMicros = time;
      scene.advancePreviewSimulation();
    }
    expect(scene.previewJudgeCount == coarseCounts && scene.previewScore == coarseScore,
           "autoplay timing and misses do not depend on render frame rate");
    for (const auto &lane : scene.previewDefinition->lanes())
      expect(!renderer.lanePressedForTesting(lane.lane),
             "autoplay releases every lane after taps and holds");
    bool triggeredMine = false;
    for (unsigned seed = 0; seed < 8; ++seed) {
      scene.previewAutoPlayRandom.seed(seed);
      scene.resetPreviewHudSample();
      scene.advancePreviewSimulation();
      triggeredMine = triggeredMine || std::ranges::any_of(
          scene.previewSimulation->replayEvents(), [](const auto &event) {
            return event.action == gameplay::GameplayReplayAction::Mine;
          });
      // Production renders between batches, retiring replaced HUD textures.
      bgfx::frame();
    }
    expect(triggeredMine, "random autoplay sometimes triggers real mine damage");

    scene.previewAutoPlay = false;
    scene.resetPreviewHudSample();
    scene.advancePreviewSimulation();
    expect(scene.previewJudgeCount.at(Poor) == chart->Meta.TotalNotes && scene.previewScore == 0,
           "turning off autoplay restores manual preview play");
  }
}

void verifyPreviewMissesAndFullCombo() {
  for (const int mode : settings_scene::kPreviewKeyModes) {
    const auto chart = settings_scene::makePreviewChart(mode);
    const auto model = buildPlayfieldChartVisualModel(*chart, 0);
    PlayfieldVisualStateStore store(model);
    Judge judge(chart->Meta.Rank);
    BMSRenderer renderer(chart.get(), judge.timingWindows, 500, true);
    SettingsScene scene;
    scene.previewChart = chart.get();
    scene.previewRenderer = &renderer;
    scene.previewVisualStateStore = &store;
    scene.previewChartVisualModel = &model;
    scene.previewPresentationEvents =
        std::make_unique<PlayfieldPresentationEventFanout>(store, renderer);
    scene.resetPreviewHudSample();
    scene.previewElapsedMicros = 900'000;
    scene.advancePreviewSimulation();
    expect(scene.previewPassedNotes == 0 && scene.previewJudgeCount.at(Poor) == 0,
           "the empty opening never judges a note before it arrives");
    scene.previewElapsedMicros = 33'000'000;
    scene.advancePreviewSimulation();
    scene.capturePreviewVisualState();
    expect(scene.previewPassedNotes == chart->Meta.TotalNotes &&
               scene.previewJudgeCount.at(Poor) == chart->Meta.TotalNotes &&
               scene.previewCombo == 0 && scene.previewScore == 0 &&
               scene.previewCapturedVisualState->lastJudge.judgement == Poor &&
               scene.previewCapturedVisualState->authority.currentGauge < 74.0F,
           "untouched preview judges every missed normal and long note once and cannot claim full combo");
    const auto &frame = *scene.previewCapturedVisualState;
    expect(frame.noteStates().size() == model.notes.size() &&
               scene.previewGameplayNotes.size() == scene.previewDefinition->noteCount(),
           "preview snapshots retain all visual notes and only gameplay sources");
    for (const auto &note : model.notes) {
      const auto *state = frame.noteState(note.id);
      const bool invisible = note.source == ChartVisualNoteSource::Invisible;
      expect(state && (state->judged || state->dead) == !invisible,
             "missed sample notes resolve independently of invisible samples");
    }
    scene.advancePreviewSimulation();
    expect(scene.previewJudgeCount.at(Poor) == chart->Meta.TotalNotes,
           "repeated preview frames do not count the same miss twice");
    scene.resetPreviewHudSample();
    const auto scratches = chart->Meta.GetScratchLaneIndices();
    for (const auto *timeline : chart->Measures.front()->TimeLines) {
      scene.previewElapsedMicros = timeline->Timing;
      scene.advancePreviewSimulation();
      for (const auto *note : timeline->Notes) {
        if (!note) continue;
        const auto *longNote = dynamic_cast<const bms_parser::LongNote *>(note);
        if (!longNote || !longNote->IsTail()) scene.pressLane(note->Lane, 0);
        if (!longNote || longNote->IsTail()) {
          const bool backSpin = longNote && longNote->Type != bms_parser::LongNoteType::LongNote &&
              std::ranges::find(scratches, note->Lane) != scratches.end();
          scene.releaseLane(note->Lane, 0, backSpin);
        }
      }
    }
    scene.previewElapsedMicros = 33'000'000;
    scene.advancePreviewSimulation();
    expect(scene.previewPassedNotes == chart->Meta.TotalNotes &&
               scene.previewCombo == chart->Meta.TotalNotes &&
               scene.previewJudgeCount.at(Poor) == 0 &&
               scene.previewScore == 2 * chart->Meta.TotalNotes,
           "hitting the entire sample including long-note tails earns full combo only at completion");
  }
}

void verifyPreviewPacemakerMatchesChartScore() {
  for (const auto mode : settings_scene::kPreviewKeyModes) {
    const auto chart = settings_scene::makePreviewChart(mode);
    const auto model = buildPlayfieldChartVisualModel(*chart, 0);
    PlayfieldVisualStateStore store(model);
    SettingsScene scene;
    scene.previewChart = chart.get();
    scene.previewVisualStateStore = &store;
    scene.previewJudgeCount = {{PGreat, 2}, {Great, 1}, {Good, 1}};
    scene.previewPassedNotes = 4;
    scene.previewScore = 5;
    scene.syncPreviewAuthority();
    const auto state = store.capture({.serial = 1});
    const auto &target = state.authority.pacemakerTarget;
    const auto &status = state.authority.pacemakerStatus;
    expect(target.totalNotes == chart->Meta.TotalNotes &&
               target.maxScore == 2 * chart->Meta.TotalNotes &&
               status.totalNotes == target.totalNotes &&
               status.maxScore == target.maxScore,
           "preview pacemaker and skin graph share the sample chart's note count and maximum EX score");
    expect(status.currentScore == 5 && status.playedNotes == 4 &&
               status.targetScore <= 8 && status.delta == 5 - status.targetScore,
           "preview pacemaker uses actual judgement score and passed notes");
  }
}

void verifyPreviewPacemakerDiff(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  SyntheticChartFixture fixture;
  const auto model = buildPlayfieldChartVisualModel(*fixture.chart, 0);
  PlayfieldVisualStateStore store(model);
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, true);
  SettingsScene scene;
  scene.previewChart = fixture.chart.get();
  scene.previewRenderer = &renderer;
  scene.previewVisualStateStore = &store;
  scene.previewPassedNotes = 1;
  scene.previewScore = 1;
  rendering::UiBatchRenderer batch;
  for (const int height : {1080, 1920}) {
    rendering::window_width = height == 1080 ? 1920 : 1080;
    rendering::window_height = height;
    auto config = presentationConfig(0);
    config.pacemakerDiffY = height == 1080 ? 0.3F : 0.7F;
    config.pacemakerDiffSizePercent = height == 1080 ? 75 : 150;
    config.pacemakerDiffBold = height == 1920;
    renderer.configure(config);
    renderer.setPacemakerTarget({});
    scene.previewJudgeFastSlowCount[Great] = {.fast = 2, .slow = 3};
    scene.syncPreviewAuthority();
    const auto captured = store.capture({.serial = 1});
    expect(captured.authority.pacemakerStatus.enabled &&
               captured.authority.pacemakerStatus.delta == 0,
           "preview capture retains its pacemaker sample");
    expect(captured.authority.loadingState == PlayfieldLoadingState::Loaded &&
               captured.authority.gameplayMode == PlayfieldGameplayMode::Play &&
               captured.authority.playerName == "Preview player" &&
               captured.authority.currentFramesPerSecond == 60 &&
               captured.authority.applicationUptimeMillis == 1234 &&
               captured.authority.maximumCombo == 24 &&
               captured.authority.stageCombo == 24 &&
               captured.authority.stagePassedNotes == 1 &&
               captured.authority.judgementFastSlowCounters.at(Great).slow == 3,
           "preview capture provides loaded gameplay, profile, telemetry, and judgement authority");
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      // Also preserve the legacy built-in timestamp rendering contract.
      renderer.render(context, kRenderMicros);
    }
    const auto *diff = renderer.judgementFeedbackTextViewsForTesting()[3];
    expect(diff->getVisible() && diff->getText() == "+0",
           "settings preview renders its pacemaker difference through the live renderer");
    expect(diff->pointSize() == (height == 1080 ? 24 : 48) &&
               (diff->fontWeight() == TextView::FontWeight::Bold) == config.pacemakerDiffBold &&
               std::abs(diff->getY() + diff->getHeight() / 2 -
                        std::lround(height * (1.0F - config.pacemakerDiffY))) <= 1,
           "preview pacemaker difference uses the selected size, weight, and position");
    bgfx::frame();
  }
  rendering::updateUIScale(kDrawableWidth, kDrawableHeight);
}

void verifyStableHudQueriesAvoidAllocations(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, true);
  auto config = presentationConfig(0);
  // Live gameplay supplies this override. The fallback is measured separately
  // by the traversal allocation check.
  config.configuredHispeed = renderer.projectionTraversal().configuredHispeed;
  renderer.configure(config);
  const auto expectedGreen = renderer.effectiveVisibleTimeGreenNumber();
  const std::vector<int> indicators{3, 1, 3, 2};
  renderer.setStartLaneIndicators(indicators);
  std::size_t allocations = 0;
  int actualGreen = 0;
  {
    test_support::AllocationSizeObserver observer;
    for (int frame = 0; frame < 4; ++frame) {
      actualGreen = renderer.effectiveVisibleTimeGreenNumber();
      renderer.setStartLaneIndicatorsVisible(frame % 2 == 0);
      renderer.setStartLaneIndicators(indicators);
    }
    allocations = observer.count();
  }
  expect(actualGreen == expectedGreen,
         "allocation-free scalar queries preserve the green number");
  expect(allocations == 0,
         "stable scalar HUD queries and indicator updates allocate nothing");
}

void verifyDeferredGameplayHudTextures(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, true);
  const auto *combo = renderer.comboTextViewForTesting();
  expect(!bgfx::isValid(combo->textureHandle()) && combo->textureWidth() > 0 &&
             combo->textureHeight() > 0,
         "HUD text retains metrics without uploading before drawing");
  rendering::UiBatchRenderer batch;
  const auto draw = [&] {
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      renderer.render(context, kRenderMicros, kRenderMicros);
    }
    bgfx::frame();
  };
  renderer.onJudge(JudgeResult(Great, -15'000), 123, 456,
                   {.songTimeMicros = kRenderMicros,
                    .visualTimeMicros = kRenderMicros,
                    .bgaTimeMicros = kRenderMicros});
  draw();
  const auto *before = renderer.judgementFeedbackTextViewsForTesting()[2];
  const auto text = before->getText();
  expect(!bgfx::isValid(before->textureHandle()) && !text.empty(),
         "visible HUD text reuses glyphs without a whole-string upload");
  renderer.setJudgementFeedbackStyle(75, true, 75, true);
  const auto *replacement = renderer.judgementFeedbackTextViewsForTesting()[2];
  expect(!bgfx::isValid(replacement->textureHandle()) &&
             replacement->getText() == text && replacement->textureWidth() > 0 &&
             replacement->textureHeight() > 0,
         "style replacement preserves text and metrics while deferring upload");
  draw();
  expect(!bgfx::isValid(replacement->textureHandle()),
         "restyled HUD text retains glyph atlas rendering");
}

void verifyIndividualJudgementLabelVisibility(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, true);
  rendering::UiBatchRenderer batch;
  auto config = presentationConfig(0);
  config.fastSlowCriteria = AppSettings::JudgementTimingDisplayCriteria::PGreatOrBelow;
  config.millisecondsCriteria = AppSettings::JudgementTimingDisplayCriteria::PGreatOrBelow;
  const auto render = [&]() {
    renderer.configure(config);
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      renderer.render(context, kRenderMicros, kRenderMicros);
    }
    bgfx::frame();
    return renderer.judgementFeedbackTextViewsForTesting();
  };
  for (const auto &hidden : player_settings::kJudgementTextVisibilityOptions) {
    config.judgementTextVisibility = {};
    config.judgementTextVisibility.*hidden.member = false;
    for (const auto judgement : {PGreat, Great, Good, Bad, Poor, Kpoor}) {
      renderer.onJudge(JudgeResult(judgement, -15'000), 123, 456,
                       {.songTimeMicros = kRenderMicros,
                        .visualTimeMicros = kRenderMicros,
                        .bgaTimeMicros = kRenderMicros});
      const auto views = render();
      expect(views[0]->getVisible() && views[0]->getText() ==
                 (judgement == hidden.judgement ? "123"
                     : JudgeResult(judgement, 0).toString() + " 123"),
             "only the selected judgement label disappears while combo stays visible");
      expect(views[1]->getVisible() && views[1]->getText() == "FAST" &&
                 views[2]->getVisible() && !views[2]->getText().empty(),
             "hiding a judgement label preserves FAST/SLOW and millisecond feedback");
    }
    renderer.onJudge(JudgeResult(hidden.judgement, 15'000), 0, 456,
                     {.songTimeMicros = kRenderMicros,
                      .visualTimeMicros = kRenderMicros,
                      .bgaTimeMicros = kRenderMicros});
    auto views = render();
    expect(!views[0]->getVisible() && views[0]->getText().empty() &&
               views[1]->getVisible() && views[1]->getText() == "SLOW",
           "hidden zero-combo judgement clears stale text but retains timing");
    config.judgementTextVisibility.*hidden.member = true;
    views = render();
    expect(views[0]->getVisible() && views[0]->getText() == hidden.label,
           "live visibility changes refresh the current label without another judgement");
  }
  config.judgementTextVisibility = {};
  config.judgementTextVisibility.combo = false;
  renderer.onJudge(JudgeResult(Great, -15'000), 123, 456,
                   {.songTimeMicros = kRenderMicros,
                    .visualTimeMicros = kRenderMicros,
                    .bgaTimeMicros = kRenderMicros});
  auto views = render();
  expect(views[0]->getVisible() && views[0]->getText() == "GREAT" &&
             !renderer.comboTextViewForTesting()->getVisible(),
         "hiding combo removes both combo readouts while preserving the judgement label");
  config.judgementTextVisibility.great = false;
  views = render();
  expect(!views[0]->getVisible() && views[0]->getText().empty() &&
             !renderer.comboTextViewForTesting()->getVisible() &&
             views[1]->getVisible() && views[1]->getText() == "FAST" &&
             views[2]->getVisible() && !views[2]->getText().empty(),
         "hiding judgement and combo together preserves timing feedback");
  config.judgementTextVisibility.combo = true;
  views = render();
  expect(views[0]->getVisible() && views[0]->getText() == "123" &&
             renderer.comboTextViewForTesting()->getVisible() &&
             renderer.comboTextViewForTesting()->getText() == "COMBO 123",
         "live combo visibility restores both current values without another judgement");
}

void verifySeparatedJudgementCombo(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, true);
  rendering::UiBatchRenderer batch;
  Recorder recorder;
  renderer.setCharacterizationRecorder(&recorder);
  auto config = presentationConfig(0);
  config.judgementTextY = 0.7f;
  config.judgementTextSizePercent = 50;
  config.judgementTextBold = false;
  config.comboTextY = 0.3f;
  config.comboTextSizePercent = 100;
  config.comboTextBold = true;
  const auto render = [&]() {
    recorder.submissions.clear();
    renderer.configure(config);
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      renderer.render(context, kRenderMicros, kRenderMicros);
    }
    bgfx::frame();
    return renderer.judgementFeedbackTextViewsForTesting()[0];
  };
  const auto accents = [&]() {
    std::vector<characterization::Rect> result;
    for (const auto &submission : recorder.submissions) {
      if (submission.kind == characterization::SubmissionKind::JudgementAccentBar)
        result.push_back(submission.rect);
    }
    return result;
  };
  renderer.onJudge(JudgeResult(Great, -15'000), 123, 456,
                   {.songTimeMicros = kRenderMicros,
                    .visualTimeMicros = kRenderMicros,
                    .bgaTimeMicros = kRenderMicros});
  expect(render()->getText() == "GREAT 123" &&
             !renderer.separatedComboTextViewForTesting()->getVisible(),
         "combined mode retains the inline combo and ignores separate styling");
  config.judgementComboSeparated = true;
  const auto *label = render();
  const auto *combo = renderer.separatedComboTextViewForTesting();
  expect(label->getText() == "GREAT" && combo->getVisible() && combo->getText() == "123",
         "separating live feedback gives judgement and combo distinct text elements");
  expect(label->pointSize() == 38 && label->fontWeight() == TextView::FontWeight::Regular &&
             combo->pointSize() == 76 && combo->fontWeight() == TextView::FontWeight::Bold,
         "separated combo has independent size and weight");
  expect(std::abs(combo->getY() + combo->getHeight() / 2 -
                 rendering::window_height * 0.7f) <= 1 &&
             std::abs(combo->getX() + combo->getWidth() / 2 - rendering::window_width / 2) <= 1,
         "separated combo uses its own centered vertical position");
  const auto originalAccents = accents();
  expect(originalAccents.size() == 1 &&
             originalAccents[0].x + originalAccents[0].width < label->getX() &&
             std::abs(originalAccents[0].y + originalAccents[0].height / 2 -
                      label->getY() - label->getHeight() / 2.0f) <= 1,
         "FAST accent is beside the judgement label");
  config.comboTextY = 0.2f;
  config.comboTextSizePercent = 150;
  config.comboTextBold = false;
  render();
  const auto movedAccents = accents();
  expect(originalAccents.size() == 1 && movedAccents.size() == 1 &&
             originalAccents[0].x == movedAccents[0].x &&
             originalAccents[0].y == movedAccents[0].y &&
             originalAccents[0].width == movedAccents[0].width &&
             originalAccents[0].height == movedAccents[0].height,
         "moving and restyling combo cannot move or resize judgement accents");
  combo = renderer.separatedComboTextViewForTesting();
  expect(combo->pointSize() == 114 && combo->fontWeight() == TextView::FontWeight::Regular &&
             std::abs(combo->getY() + combo->getHeight() / 2 -
                      rendering::window_height * 0.8f) <= 1,
         "separated combo style and position update without a new judgement");
  config.judgementTextVisibility.great = false;
  expect(!render()->getVisible() && renderer.separatedComboTextViewForTesting()->getVisible() &&
             accents().empty(),
         "hidden judgement removes its accent bars while separated combo stays visible");
  config.judgementTextVisibility.great = true;
  config.judgementTextVisibility.combo = false;
  expect(render()->getVisible() && !renderer.separatedComboTextViewForTesting()->getVisible() &&
             !accents().empty(),
         "hidden separated combo preserves judgement and accent bars");
  config.judgementTextVisibility.combo = true;
  config.judgementComboSeparated = false;
  expect(render()->getText() == "GREAT 123" &&
             !renderer.separatedComboTextViewForTesting()->getVisible(),
         "returning to combined mode restores inline combo without stale separate text");
  config.judgementComboSeparated = true;
  renderer.onJudge(JudgeResult(Bad, 15'000), 0, 456,
                   {.songTimeMicros = kRenderMicros,
                    .visualTimeMicros = kRenderMicros,
                    .bgaTimeMicros = kRenderMicros});
  expect(render()->getText() == "BAD" && !renderer.separatedComboTextViewForTesting()->getVisible(),
         "combo breaks clear the separated combo text");
}

void verifyJudgementFeedbackStyles(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, true);
  rendering::UiBatchRenderer batch;
  auto config = presentationConfig(0);
  renderer.setPacemakerTarget({.enabled = true, .label = "AAA", .finalScore = 9999,
                                .maxScore = 9999, .totalNotes = 1000});
  renderer.setPacemakerStatus({.enabled = true, .label = "AAA", .currentScore = 1234,
                                .targetScore = 1200, .delta = 34, .playedNotes = 600});
  const auto render = [&]() {
    renderer.configure(config);
    renderer.onJudge(JudgeResult(Great, -15'000), 1234, 9999,
                     {.songTimeMicros = kRenderMicros,
                      .visualTimeMicros = kRenderMicros,
                      .bgaTimeMicros = kRenderMicros});
    batch.beginFrame();
    RenderContext context(batch);
    {
      RenderContext::UiBatchScope scope(context);
      renderer.render(context, kRenderMicros, kRenderMicros);
    }
    bgfx::frame();
    return renderer.judgementFeedbackTextViewsForTesting();
  };
  for (const auto orientation : {AppSettings::PresentationOrientation::Landscape,
                                 AppSettings::PresentationOrientation::Portrait}) {
    const AppSettings::PresentationSettings defaults(orientation);
    const bool portrait = orientation == AppSettings::PresentationOrientation::Portrait;
    rendering::window_width = portrait ? 1080 : 1920;
    rendering::window_height = portrait ? 1920 : 1080;
    config.judgementTextY = defaults.judgementTextY;
    config.judgementTimingY = defaults.judgementTimingY;
    config.pacemakerDiffY = defaults.pacemakerDiffY;
    config.judgementTextSizePercent = defaults.judgementTextSizePercent;
    config.judgementTextBold = defaults.judgementTextBold;
    config.judgementTimingSizePercent = defaults.judgementTimingSizePercent;
    config.judgementTimingBold = defaults.judgementTimingBold;
    config.pacemakerDiffSizePercent = defaults.pacemakerDiffSizePercent;
    config.pacemakerDiffBold = defaults.pacemakerDiffBold;
    const auto views = render();
    expect(views[0]->pointSize() == 38 && views[1]->pointSize() == 21 &&
               views[2]->pointSize() == 21 && views[3]->pointSize() == 32,
           "default feedback retains the original point sizes");
    expect(std::ranges::all_of(views, [](const auto *view) {
             return view->fontWeight() == TextView::FontWeight::Regular;
           }), "default feedback uses regular weight");
    expect(views[1]->getY() + views[1]->getHeight() + 2 == views[0]->getY() &&
               views[3]->getY() + views[3]->getHeight() + 2 == views[1]->getY(),
           "default positions retain two-pixel gaps: judge=" +
               std::to_string(views[0]->getY()) + "/" + std::to_string(views[0]->getHeight()) +
               ", timing=" + std::to_string(views[1]->getY()) + "/" + std::to_string(views[1]->getHeight()) +
               ", pacemaker=" + std::to_string(views[3]->getY()) + "/" + std::to_string(views[3]->getHeight()));
  }
  for (const auto textPercent : {25, 50, 100, 200, 500, 100}) {
    config.judgementTextSizePercent = textPercent;
    config.judgementTextBold = textPercent != 100;
    config.judgementTimingSizePercent = 525 - textPercent;
    config.judgementTimingBold = !config.judgementTextBold;
    config.pacemakerDiffSizePercent = textPercent;
    config.pacemakerDiffBold = !config.judgementTextBold;
    for (const int width : {1080, 1920}) {
      rendering::window_width = width;
      rendering::window_height = width == 1080 ? 1920 : 1080;
      const auto views = render();
      expect(views[0]->pointSize() == std::lround(76 * textPercent / 100.0f) &&
                 views[1]->pointSize() == std::lround(42 * (525 - textPercent) / 100.0f) &&
                 views[2]->pointSize() == views[1]->pointSize() &&
                 views[3]->pointSize() == std::lround(32 * textPercent / 100.0f),
             "all feedback sizes update live across the complete range");
      expect((views[0]->fontWeight() == TextView::FontWeight::Bold) == config.judgementTextBold &&
                 (views[1]->fontWeight() == TextView::FontWeight::Bold) == config.judgementTimingBold &&
                 views[2]->fontWeight() == views[1]->fontWeight() &&
                 (views[3]->fontWeight() == TextView::FontWeight::Bold) == config.pacemakerDiffBold,
             "feedback boldness updates independently");
      for (const auto *view : views) {
        expect(view->getVisible() && !view->getText().empty() &&
                   view->getContentWidth() > 0 && view->getContentHeight() > 0 &&
                   view->getX() >= 0 && view->getY() >= 0 &&
                   view->getX() + view->getWidth() <= rendering::window_width &&
                   view->getY() + view->getHeight() <= rendering::window_height,
               "feedback text boxes remain visible and within both viewport orientations");
      }
      expect(views[1]->getX() + views[1]->getWidth() <= views[2]->getX(),
             "large FAST/SLOW and millisecond text have separate fitting bounds");
    }
  }
  config.judgementTextSizePercent = 100;
  config.judgementTimingSizePercent = 100;
  config.pacemakerDiffSizePercent = 100;
  for (const int height : {1080, 1920}) {
    rendering::window_height = height;
    config.judgementTextY = 0.3F;
    config.judgementTimingY = 0.5F;
    config.pacemakerDiffY = 0.7F;
    const auto initial = render();
    const int judgeY = initial[0]->getY();
    const int timingY = initial[1]->getY();
    const int pacemakerY = initial[3]->getY();
    config.judgementTextY = 0.4F;
    auto views = render();
    expect(views[0]->getY() < judgeY && views[1]->getY() == timingY &&
               views[3]->getY() == pacemakerY,
           "moving judgment leaves FAST/SLOW and pacemaker unchanged");
    const int movedJudgeY = views[0]->getY();
    config.judgementTimingY = 0.6F;
    views = render();
    expect(views[0]->getY() == movedJudgeY && views[1]->getY() < timingY &&
               views[2]->getY() == views[1]->getY() && views[3]->getY() == pacemakerY,
           "moving FAST/SLOW and milliseconds leaves judgment and pacemaker unchanged");
    const int movedTimingY = views[1]->getY();
    config.pacemakerDiffY = 0.8F;
    views = render();
    expect(views[0]->getY() == movedJudgeY && views[1]->getY() == movedTimingY &&
               views[3]->getY() < pacemakerY,
           "moving pacemaker leaves judgment and FAST/SLOW unchanged");
  }
  rendering::updateUIScale(kDrawableWidth, kDrawableHeight);
}

void verifyNoteBoundsReachScreenEdgesAfterRotation() {
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, false);
  for (const auto size : {std::pair{1280, 720}, std::pair{1170, 2532},
                          std::pair{1536, 2048}, std::pair{1280, 720}}) {
    const bool portrait = size.second > size.first;
    rendering::window_width = portrait ? 1080 : 1920;
    rendering::window_height = size.second * rendering::window_width / size.first;
    const float angle = portrait ? 0.0F : 13.4F;
    const bx::Vec3 eye{4.0F, 2.0F - std::tan(bx::toRad(angle)) * 2.1F, -2.1F};
    rendering::game_camera.edit().setPosition(eye).setLookAt({4, 2, 0})
        .setFov(120).setAspectRatio(float(size.first) / size.second)
        .setViewRect(13, 17, size.first, size.second).commit();
    rendering::game_camera.render();
    renderer.configure({.orientation = portrait ? player_settings::PresentationOrientation::Portrait
                                                : player_settings::PresentationOrientation::Landscape,
                        .laneLength = portrait ? 16.0F : 8.0F,
                        .laneAngleDegrees = angle});
    const auto traversal = renderer.projectionTraversal();
    const auto top = rendering::game_camera.project({4, traversal.upperBound, 0});
    const auto bottom = rendering::game_camera.project({4, traversal.lowerBound, 0});
    expect(std::abs(top.y - 17) < 0.05F &&
               std::abs(bottom.y - 17 - size.second) < 0.05F,
           "note culling bounds project to the actual drawable viewport edges in both orientations");
    expect(traversal.lowerBound < 0 && traversal.upperBound > 0,
           "the visible note interval includes both sides of the judgement line");
  }
  rendering::updateUIScale(kDrawableWidth, kDrawableHeight);
}

void verifyExplicitZeroConfiguredHispeedDoesNotFallBack() {
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, false);
  renderer.configure({.visibleTimeDurationMilliseconds = 500,
                      .configuredHispeed = 0.0F,
                      .hispeedMultiplier = 1.0F,
                      .laneCoverEnabled = true,
                      .noteStartPositionPercent = 100});

  const auto traversal = renderer.projectionTraversal();
  expect(traversal.configuredHispeed == 0.0F,
         "an explicit zero live Hi-Speed is not replaced by legacy duration "
         "fallback");
  expect(renderer.effectiveVisibleTimeGreenNumber() == 0,
         "a fully covered zero Hi-Speed follows Java currentduration");
}

void verifyBuiltInLiftMovesJudgementAndScrollOrigin(const RenderTarget &target) {
  configureGeometryAndViews(target.framebuffer);
  SyntheticChartFixture fixture;
  Judge judge(fixture.chart->Meta.Rank);
  BMSRenderer renderer(fixture.chart.get(), judge.timingWindows, 500, false);
  PlayfieldVisualState state;
  state.configuration = presentationConfig(20);
  state.authority = authorityFor(*fixture.chart, 20);
  renderer.configure(state.configuration);
  const auto original = renderer.projectionTraversal();
  state.clock.serial = 1;
  state.authority.liftEnabled = true;
  state.authority.liftRatio = 0.25F;
  expect(renderer.prepareFrame(state, {.frameSerial = 1,
                                       .useParserBackedBuiltInTraversal = true}) ==
             PresentationFrameOutcome::Ready,
         "lift frame prepares successfully");
  const auto lifted = renderer.projectionTraversal();
  expect(std::abs(lifted.judgeY - (original.judgeY +
             (original.upperBound - original.judgeY) * 0.25F)) < 0.0001F,
         "LIFT raises the built-in judgement line by a quarter of the lane");
  expect(std::abs(lifted.rxhs - original.rxhs * 0.75F) < 0.0001F,
         "LIFT scales note travel to the remaining lane height");
  expect(std::abs(lifted.noteVisibleUpperBound - (lifted.judgeY +
             (lifted.upperBound - lifted.judgeY) * 0.8F)) < 0.0001F,
         "SUDDEN+ is measured relative to the lifted judgement line");

  state.clock.serial = 2;
  state.authority.hiddenEnabled = true;
  state.authority.hiddenRatio = 0.25F;
  bgfx::touch(rendering::clear_view);
  rendering::UiBatchRenderer batch;
  batch.beginFrame();
  RenderContext context(batch);
  {
    RenderContext::UiBatchScope scope(context);
    renderer.render(context, state, {.frameSerial = 2,
                                     .useParserBackedBuiltInTraversal = true});
  }
  const auto pixels = readPixels(target);
  const float remaining = lifted.upperBound - lifted.judgeY;
  const auto pixelAt = [&](float y) {
    const auto screen = rendering::game_camera.project(
        {gameplay_geometry::kPlayAreaCenterX, y, 0});
    const int px = std::clamp(static_cast<int>(screen.x), 0, int(kDrawableWidth) - 1);
    const int py = std::clamp(static_cast<int>(screen.y), 0, int(kDrawableHeight) - 1);
    const auto offset = (py * kDrawableWidth + px) * 4;
    return std::array<int, 3>{pixels[offset], pixels[offset + 1], pixels[offset + 2]};
  };
  const std::array coverColor{9, 12, 18};
  expect(pixelAt(lifted.judgeY * 0.5F) == coverColor,
         "LIFT paints the area below the raised judgement line");
  expect(pixelAt(lifted.judgeY + remaining * 0.1F) == coverColor,
         "HIDDEN+ masks the lane above the lifted judgement line");
  expect(pixelAt(lifted.judgeY + remaining * 0.5F) != coverColor,
         "combined covers retain a visible window between their edges");
  if (const char *directory = std::getenv("ASOBMASHOW_BUILTIN_ARTIFACT_DIR")) {
    std::filesystem::create_directories(directory);
    expect(lodepng::encode((std::filesystem::path(directory) / "lane-covers.png").string(),
                           pixels, kDrawableWidth, kDrawableHeight) == 0,
           "combined lane cover inspection image encodes");
  }
}

} // namespace

int main() {
  if (!SDL_Init(0)) {
    std::cerr << "FAIL: SDL timer initialization failed: " << SDL_GetError()
              << '\n';
    return 1;
  }

  bgfx::Init init;
  init.type = bgfx::RendererType::Metal;
  init.fallback = false;
  init.resolution.width = 0;
  init.resolution.height = 0;
  if (!bgfx::init(init)) {
    std::cerr << "FAIL: headless Metal initialization failed\n";
    SDL_Quit();
    return 1;
  }

  const auto *caps = bgfx::getCaps();
  expect(bgfx::getRendererType() == bgfx::RendererType::Metal,
         "characterization executes on Metal without backend fallback");
  expect(caps != nullptr && (caps->supported & BGFX_CAPS_TEXTURE_BLIT) != 0 &&
             (caps->supported & BGFX_CAPS_TEXTURE_READ_BACK) != 0,
         "Metal supports texture blit and readback");

  rendering::PosColorVertex::init();
  rendering::PosTexVertex::init();
  rendering::PosTexCoord0Vertex::init();
  RenderTarget target = createRenderTarget();
  RenderTarget msaaTarget = createRenderTarget(BGFX_TEXTURE_RT_MSAA_X4);

  if (failures == 0) {
    try {
      verifyRadialGradientPixels(msaaTarget, true);
      verifyCoveredBeamPixels(msaaTarget);
      verifyRadialGradientPixels(target);
      verifyInvisibleBeamUpload(target);
      verifyCoveredBeamPixels(target);
      verifyKeybombVertexReuse(target);
      verifyKeybombPreview(target);
      verifyKeybombRendering(target);
      verifyCompletionCelebration(target);
      verifyJudgementIndicatorContinuousAverage(target);
      verifyCapturedFrameRetainsContinuousAverage(target);
      verifySelectedSkinTimingPointerStaysOnScreen(target);
      verifyPreparedPresentationIsOneShot(target);
      verifyRenderDoesNotRewindPreparedTraversal(target);
      verifySerialOrderingAndReset();
      verifyPrepareFailurePrecedesSubmission();
      verifySubmissionFailurePropagatesAfterConsumption();
      verifyFactoryUsesBorrowedNonNullChart();
      verifyBuiltInTimingWindowsFollowPracticeJudgePlan();
      verifyTerminalZeroNoteRowsAdvanceLegacyScroll(target);
      verifyFinalMeasureTailAdvancesLegacyScroll(target);

      const auto before =
          renderScenario(target, kBeforeCoverPercent, false);
      const auto after = renderScenario(target, kAfterCoverPercent, true);
      verifyBehavioralCoverage(before, after);
      for (const auto &submission : after.recorder.submissions) {
        if (submission.kind == characterization::SubmissionKind::LongHead &&
            submission.timelineMicros == 1'100'000) {
          expect(submission.rect.y + submission.rect.height <= after.recorder.frames[0].lowerBound + 0.00001F,
                 "retained expired long-note heads stay fully below the screen edge");
        }
      }
      verifyNoteTraceComparisonPreservesRenderSemantics(after);
      verifyOrUpdateJson(buildCharacterization(before, after));
      verifyOrUpdatePng(after.rgba);

      const auto legacyPastInvisible = renderScenario(
          target, kAfterCoverPercent, true, ScenarioRenderPath::Legacy,
          kPastInvisibleRenderMicros, kCapturedEquivalenceFrameSerial, true);
      const auto capturedPastInvisible = renderScenario(
          target, kAfterCoverPercent, true, ScenarioRenderPath::Captured,
          kPastInvisibleRenderMicros, kCapturedEquivalenceFrameSerial, true);
      verifyCapturedOverloadEquivalence(legacyPastInvisible,
                                        capturedPastInvisible);

      const auto legacyCursorAdvanced = renderScenario(
          target, kAfterCoverPercent, true, ScenarioRenderPath::Legacy,
          kPastInvisibleRenderMicros, kCapturedEquivalenceFrameSerial, true,
          true);
      const auto capturedCursorAdvanced = renderScenario(
          target, kAfterCoverPercent, true, ScenarioRenderPath::Captured,
          kPastInvisibleRenderMicros, kCapturedEquivalenceFrameSerial, true,
          true);
      expect(std::ranges::any_of(
                 capturedCursorAdvanced.projection.builtInPlan.longNotes,
                 [](const auto &longNote) {
                   return longNote.headTimeMicros == 1'100'000 &&
                          longNote.tailTimeMicros == 3'600'000;
                 }),
             "cursor-advanced capture retains the LN spanning the renderer "
             "start cursor");
      verifyCapturedOverloadEquivalence(legacyCursorAdvanced,
                                        capturedCursorAdvanced);
      verifyVisibleTimeDurationUsesMilliseconds();
      verifyGreenNumberUsesLiveConfiguredHispeed();
      verifyLogicalJudgementLine(target);
      verifyExplicitZeroConfiguredHispeedDoesNotFallBack();
      verifyBuiltInLiftMovesJudgementAndScrollOrigin(target);
      verifyPreparedFrameRetainsRecentJudgementIndicatorSamples();
      verifyTimingOnlySampleDoesNotBecomeAHudJudgement();
      verifyPreparedFrameKeepsTheLatestNonSampledJudgementForHudText();
      verifyStableHudQueriesAvoidAllocations(target);
      verifyRoundedRectangleSamples(target);
      verifyCapturedTouchesAvoidReconstruction();
      verifyCapturedTouchSnapshotRendering(target);
      verifyDeferredGameplayHudTextures(target);
      verifyPreparedFrameUsesSavedBestGhostForBuiltInBestPacemaker();
      verifyPreparedFrameKeepsLinearBestPacemakerWithoutSavedGhost();
      verifyPreparedFrameKeepsPacemakerOffWithSavedBestGhost();
      verifySkinFallbackKeepsSpanningHolds(target);
      verifyTimelineMembershipDoesNotAllocatePerRow(target);
      const auto legacyRightScratch = renderScenario(
          target, kAfterCoverPercent, true, ScenarioRenderPath::Legacy,
          kRenderMicros, 41, true, false, true);
      const auto capturedRightScratch = renderScenario(
          target, kAfterCoverPercent, true, ScenarioRenderPath::Captured,
          kRenderMicros, 41, true, false, true);
      verifyCapturedOverloadEquivalence(legacyRightScratch, capturedRightScratch);
      verifyCustomNoteAppearance(target);
      verifyCustomLaneAppearance(target);
      verifyColorPickerPixels(target);
      verifyColorPickerPopupPixels(target);
      verifyScratchGradientAndPlainMines(target);
      verifyScratchlessChartEligibility();
      verifyKeyboardLanePresentation(target);
      verifyEmptyScratchLanePresentation(target);
      verifyScratchLanePosition(target);
      verifyPreviewInputLanePosition(target);
      verifyLegacyAuthoredSkinTouchRouting();
      verifyLegacyScratchlessTouchLayout(target);
  verifyPreviewLaneCoverHandleDrag(target);
  verifyPreviewKeyModeTouchRouting(target);
  verifyPreviewScratchUsesLiveHoldState(target);
      verifyPreviewPacemakerDiff(target);
      verifyPreviewPacemakerMatchesChartScore();
  verifyPreviewNotesMoveThroughoutOpening();
  verifyPreviewScoreUsesRealJudgements();
  verifyCalibrationUsesJudgedTargets();
  verifyCalibrationOffsetOnlyMovesNotes(target);
  verifyCalibrationFeedbackVisibility(target);
  verifyDenseCalibrationHasChartSizedJudgementBuffers();
  verifyPreviewInputTimingSamples();
  verifyPreviewPause();
  verifyPausedAppearanceDraftUpdatesAndRestoresPreview();
  verifyPreviewAutoPlay();
  verifyPreviewMissesAndFullCombo();
      verifyIndividualJudgementLabelVisibility(target);
      verifySeparatedJudgementCombo(target);
      verifyJudgementFeedbackStyles(target);
      verifyNoteBoundsReachScreenEdgesAfterRotation();
    } catch (const std::exception &error) {
      std::cerr << "FAIL: characterization threw: " << error.what() << '\n';
      ++failures;
    }
  }

  destroyRenderTarget(msaaTarget);
  destroyRenderTarget(target);
  rendering::ShaderManager::getInstance().release();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::frame();
  bgfx::frame();
  bgfx::shutdown();
  SDL_Quit();

  if (failures != 0) {
    return 1;
  }
  std::cout << "Built-in renderer characterization tests passed\n";
  return 0;
}
