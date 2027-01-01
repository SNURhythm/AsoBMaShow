#pragma once

#include "../BeatorajaInteger.h"
#include "../ChartTiming.h"
#include "../view/TextRange.h"
#include <algorithm>
#include <string_view>

namespace chart_source {
inline bool isBmson(const bms_parser::ChartMeta &meta) {
  return meta.Values.contains("bmson.version");
}

inline std::string decode(const std::vector<unsigned char> &bytes,
                          bool bmson = false) {
  // JSON is UTF-8 even when it has no line breaks or BMS header markers.
  const auto decoded = bmson ? std::string(bytes.begin(), bytes.end())
                             : bms_parser::Parser::DecodeText(bytes);
  std::string text;
  text.reserve(decoded.size());
  const size_t begin = bmson && decoded.starts_with("\xef\xbb\xbf") ? 3 : 0;
  for (size_t i = begin; i < decoded.size(); ++i) {
    if (decoded[i] == '\r') {
      text += '\n';
      if (i + 1 < decoded.size() && decoded[i + 1] == '\n') ++i;
    } else text += decoded[i];
  }
  return text;
}

struct RandomOption {
  size_t index; // Index in the parser's complete RANDOM sequence.
  int maxValue;
  int selectedValue;
  int depth;
  size_t sourceLine;
};

// The decoder consumes RANDOMs inside skipped branches, consults only the
// innermost IF, and ignores ELSE/SETRANDOM. Share this walk between the menu
// and the byte ranges so a hidden choice never shifts a later one.
class BranchSelection {
public:
  explicit BranchSelection(const std::vector<int> &values) : values_(values) {}

  bool includes(std::string_view line, size_t sourceLine = 0,
                std::vector<RandomOption> *options = nullptr) {
    if (line.empty() || line.front() != '#') return false;
    const auto directive = [&](std::string_view prefix) {
      if (line.size() < prefix.size()) return false;
      for (size_t i = 0; i < prefix.size(); ++i) {
        const char c = line[i] >= 'a' && line[i] <= 'z' ? line[i] - 'a' + 'A' : line[i];
        if (c != prefix[i]) return false;
      }
      return true;
    };
    const auto integer = [&](size_t commandLength) -> std::optional<int> {
      // The parser skips one UTF-16 unit after the command, then Java trim().
      auto start = commandLength;
      const auto separator = beatoraja_integer::nextUtf8CodePoint(line, start);
      if (!separator || *separator > 0xffff) return std::nullopt;
      auto value = line.substr(start);
      while (!value.empty() && static_cast<unsigned char>(value.front()) <= 0x20)
        value.remove_prefix(1);
      while (!value.empty() && static_cast<unsigned char>(value.back()) <= 0x20)
        value.remove_suffix(1);
      return beatoraja_integer::parse(value);
    };
    const bool active = skipped_.empty() || !skipped_.back();
    if (directive("#RANDOM")) {
      if (const auto maximum = integer(7)) {
        if (index_ >= values_.size()) {
          incomplete_ = true;
          return false;
        }
        const int selected = values_[index_];
        if (options && active && *maximum > 0)
          options->push_back({index_, *maximum, std::clamp(selected, 1, *maximum),
                              static_cast<int>(stack_.size()), sourceLine});
        stack_.push_back(selected);
        ++index_;
      }
      return false;
    }
    if (directive("#IF")) {
      if (!stack_.empty()) {
        if (const auto value = integer(3)) skipped_.push_back(stack_.back() != *value);
      }
      return false;
    }
    if (directive("#ENDIF")) {
      if (!skipped_.empty()) skipped_.pop_back();
      return false;
    }
    if (directive("#ENDRANDOM")) {
      if (!stack_.empty()) stack_.pop_back();
      return false;
    }
    return active && !incomplete_;
  }

private:
  const std::vector<int> &values_;
  std::vector<int> stack_;
  std::vector<bool> skipped_;
  size_t index_ = 0;
  bool incomplete_ = false;
};

inline size_t headerOffset(std::string_view text, const bms_parser::ChartMeta &meta) {
  return meta.UsesRevisedBmsHeaders && text.starts_with("\xef\xbb\xbf") ? 3 : 0;
}

inline std::vector<RandomOption> randomOptions(
    const std::vector<unsigned char> &bytes, const bms_parser::ChartMeta &meta) {
  std::vector<RandomOption> options;
  if (isBmson(meta) || meta.RandomValues.empty()) return options;
  const auto document = decode(bytes);
  std::string_view text(document);
  text.remove_prefix(headerOffset(text, meta));
  BranchSelection branches(meta.RandomValues);
  size_t row = 0;
  while (!text.empty()) {
    const auto end = text.find('\n');
    branches.includes(text.substr(0, end), ++row, &options);
    if (end == std::string_view::npos) break;
    text.remove_prefix(end + 1);
  }
  return options;
}

// Byte offsets into the decoded UTF-8 source.
inline std::vector<text_range::Range> highlights(
    std::string_view text, const bms_parser::Chart &chart,
    long long startMicros, long long endMicros) {
  std::vector<text_range::Range> result;
  if (isBmson(chart.Meta) || endMicros <= startMicros) return result;
  std::vector<double> measurePositions;
  double position = 0;
  std::vector<const bms_parser::TimeLine *> timelines;
  for (const auto *measure : chart.Measures) {
    measurePositions.push_back(position);
    position += measure->Scale;
    for (const auto *timeline : measure->TimeLines) timelines.push_back(timeline);
  }
  std::stable_sort(timelines.begin(), timelines.end(), [](auto *a, auto *b) {
    return a->BeatPosition < b->BeatPosition;
  });
  const auto timeAt = [&](double beat) {
    const auto next = std::upper_bound(timelines.begin(), timelines.end(), beat,
        [](double value, const auto *timeline) { return value < timeline->BeatPosition; });
    if (next == timelines.begin()) return 0LL;
    const auto &timeline = **std::prev(next);
    if (std::abs(beat - timeline.BeatPosition) < 1e-10) return timeline.Timing;
    if (!(timeline.Bpm > 0)) return timeline.Timing;
    return chart_timing::add(chart_timing::stopEnd(timeline),
        chart_timing::rounded((beat - timeline.BeatPosition) * 240000000.0 / timeline.Bpm));
  };
  const auto append = [&](size_t begin, size_t end) {
    if (!result.empty() && result.back().end == begin) result.back().end = end;
    else result.push_back({begin, end});
  };
  BranchSelection branches(chart.Meta.RandomValues);
  for (size_t offset = headerOffset(text, chart.Meta); offset < text.size();) {
    const auto newline = text.find('\n', offset);
    const auto end = newline == std::string_view::npos ? text.size() : newline;
    const auto line = text.substr(offset, end - offset);
    const size_t lineOffset = offset;
    offset = newline == std::string_view::npos ? text.size() : newline + 1;
    if (!branches.includes(line)) continue;
    if (line.size() < 8 || line[0] != '#' || line[6] != ':' ||
        !std::all_of(line.begin() + 1, line.begin() + 4, [](char c) { return c >= '0' && c <= '9'; })) continue;
    const size_t measure = (line[1] - '0') * 100 + (line[2] - '0') * 10 + line[3] - '0';
    if (measure >= chart.Measures.size()) continue;
    const auto data = line.substr(7);
    const double base = measurePositions[measure];
    if (line.substr(4, 2) == "02" || line.substr(4, 2) == "06") {
      const auto time = timeAt(base);
      if (time >= startMicros && time < endMicros) append(lineOffset + 7, end);
      continue;
    }
    // BMS channel objects are two ASCII characters; an odd trailing character
    // is ignored by the loader. Keep empty (00) cells visible for selected rests.
    if (!std::all_of(data.begin(), data.end(), [](unsigned char c) { return c < 0x80; })) continue;
    const size_t cells = data.size() / 2;
    for (size_t cell = 0; cell < cells; ++cell) {
      const auto time = timeAt(base + (static_cast<double>(cell) / cells) * chart.Measures[measure]->Scale);
      if (time >= startMicros && time < endMicros)
        append(lineOffset + 7 + cell * 2, lineOffset + 9 + cell * 2);
    }
  }
  return result;
}
} // namespace chart_source
