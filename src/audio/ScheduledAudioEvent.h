#pragma once

#include "../bms_parser.hpp"
#include "AudioMix.h"

struct ScheduledAudioEvent {
  long long timeMicros = 0;
  int wav = bms_parser::Parser::NoWav;
  audio::Bus bus = audio::Bus::Bgm;
  std::uint64_t voiceId = 0;
  bool setVoiceGain = false;
  float gain = 1.0F;
};
