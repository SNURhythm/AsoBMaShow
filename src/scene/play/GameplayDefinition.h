#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace bms_parser {
class Chart;
class Note;
}

namespace gameplay {

using NoteId = std::uint32_t;
inline constexpr NoteId kInvalidNoteId =
    std::numeric_limits<NoteId>::max();

enum class NoteKind { Normal, LongHead, LongTail, Landmine };
enum class LongNoteRule { None, Classic, Charge, HellCharge };

struct NoteDefinition {
  NoteId id = kInvalidNoteId;
  int lane = -1;
  std::int64_t timingMicros = 0;
  int wav = 0;
  NoteKind kind = NoteKind::Normal;
  LongNoteRule longNoteRule = LongNoteRule::None;
  NoteId pairId = kInvalidNoteId;
  bool scratchLane = false;
  float mineDamage = 0.0F;
  bool inActiveSlot = true;
};

struct KeysoundSourceDefinition {
  NoteId id = kInvalidNoteId;
  int lane = -1;
  std::int64_t timingMicros = 0;
  int wav = 0;
};

struct LaneDefinition {
  int lane = -1;
  std::vector<NoteId> noteIds;
  std::vector<NoteId> keysoundNoteIds;
};

struct GameplayChartMetadata {
  int totalNotes = 0;
  int keyMode = 7;
  bool hasGaugeTotal = false;
  double gaugeTotal = 0.0;
  bool gaugeTotalIsRelative = false;
  std::int64_t finalNoteTimeMicros = 0;
  std::int64_t finalTimelineTimeMicros = 0;
};

class GameplayDefinition {
public:
  [[nodiscard]] std::size_t noteCount() const noexcept;
  [[nodiscard]] const NoteDefinition &note(NoteId id) const;
  [[nodiscard]] std::size_t keysoundSourceCount() const noexcept;
  [[nodiscard]] const KeysoundSourceDefinition &
  keysoundSource(NoteId id) const;
  [[nodiscard]] std::span<const NoteId> laneNotes(int lane) const noexcept;
  [[nodiscard]] std::span<const NoteId>
  laneKeysoundNotes(int lane) const noexcept;
  [[nodiscard]] std::span<const LaneDefinition> lanes() const noexcept;
  [[nodiscard]] GameplayChartMetadata metadata() const noexcept;
  [[nodiscard]] std::span<const NoteId>
  chronologicalNotes() const noexcept;
  [[nodiscard]] std::span<const NoteId> hellChargeHeads() const noexcept;

private:
  friend GameplayDefinition buildGameplayDefinition(
      const bms_parser::Chart &, int, std::vector<bms_parser::Note *> *);
  GameplayChartMetadata metadata_;
  std::vector<NoteDefinition> notes_;
  std::vector<KeysoundSourceDefinition> keysoundSources_;
  std::vector<LaneDefinition> lanes_;
  std::vector<NoteId> chronologicalNoteIds_;
  std::vector<NoteId> hellChargeHeadIds_;
};

// The optional scene lookup follows the same IDs without storing parser
// pointers in the worker's immutable definition.
GameplayDefinition buildGameplayDefinition(
    const bms_parser::Chart &chart, int longNoteModeOverride,
    std::vector<bms_parser::Note *> *sceneNotes = nullptr);

} // namespace gameplay
