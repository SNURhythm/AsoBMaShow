#include "AudioPreparationBudget.h"
#define MINIAUDIO_IMPLEMENTATION
#include "AudioWrapper.h"
#include "AudioFrameTiming.h"
#include "ScheduledAudioEvent.h"
#include <stdexcept>
#include <SDL3/SDL.h>
#include "decoder.h"
#include "DecodedAssetCache.h"
#include <sndfile.h>
#include <stdio.h>
#include <mutex>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <thread>

// Biquad Implementation
void Biquad::processStereo(float *buffer, size_t frameCount) {
  for (size_t i = 0; i < frameCount; ++i) {
    // Left Channel
    float inL = buffer[i * 2];
    float outL = inL * b0 + z1;
    z1 = inL * b1 + z2 - a1 * outL;
    z2 = inL * b2 - a2 * outL;
    buffer[i * 2] = outL;

    // Right Channel
    float inR = buffer[i * 2 + 1];
    float outR = inR * b0 + z1_r;
    z1_r = inR * b1 + z2_r - a1 * outR;
    z2_r = inR * b2 - a2 * outR;
    buffer[i * 2 + 1] = outR;
  }
}

void Biquad::setLowShelf(float fs, float f0, float gainDb, float Q) {
  float A = std::pow(10.0f, gainDb / 40.0f);
  float w0 = 2.0f * 3.14159265f * f0 / fs;
  float alpha = std::sin(w0) / (2.0f * Q);
  float cosw0 = std::cos(w0);

  float b0_tmp =
      A * ((A + 1.0f) - (A - 1.0f) * cosw0 + 2.0f * std::sqrt(A) * alpha);
  float b1_tmp = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cosw0);
  float b2_tmp =
      A * ((A + 1.0f) - (A - 1.0f) * cosw0 - 2.0f * std::sqrt(A) * alpha);
  float a0_tmp = (A + 1.0f) + (A - 1.0f) * cosw0 + 2.0f * std::sqrt(A) * alpha;
  float a1_tmp = -2.0f * ((A - 1.0f) + (A + 1.0f) * cosw0);
  float a2_tmp = (A + 1.0f) + (A - 1.0f) * cosw0 - 2.0f * std::sqrt(A) * alpha;

  b0 = b0_tmp / a0_tmp;
  b1 = b1_tmp / a0_tmp;
  b2 = b2_tmp / a0_tmp;
  a1 = a1_tmp / a0_tmp;
  a2 = a2_tmp / a0_tmp;
}

void Biquad::setHighShelf(float fs, float f0, float gainDb, float Q) {
  float A = std::pow(10.0f, gainDb / 40.0f);
  float w0 = 2.0f * 3.14159265f * f0 / fs;
  float alpha = std::sin(w0) / (2.0f * Q);
  float cosw0 = std::cos(w0);

  float b0_tmp =
      A * ((A + 1.0f) + (A - 1.0f) * cosw0 + 2.0f * std::sqrt(A) * alpha);
  float b1_tmp = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosw0);
  float b2_tmp =
      A * ((A + 1.0f) + (A - 1.0f) * cosw0 - 2.0f * std::sqrt(A) * alpha);
  float a0_tmp = (A + 1.0f) - (A - 1.0f) * cosw0 + 2.0f * std::sqrt(A) * alpha;
  float a1_tmp = 2.0f * ((A - 1.0f) - (A + 1.0f) * cosw0);
  float a2_tmp = (A + 1.0f) - (A - 1.0f) * cosw0 - 2.0f * std::sqrt(A) * alpha;

  b0 = b0_tmp / a0_tmp;
  b1 = b1_tmp / a0_tmp;
  b2 = b2_tmp / a0_tmp;
  a1 = a1_tmp / a0_tmp;
  a2 = a2_tmp / a0_tmp;
}

// --- Reverb Helper Implementations ---

void CombFilter::init(size_t size) {
  buffer.resize(size, 0.0f);
  index = 0;
  filterStore = 0.0f;
}

float CombFilter::process(float input) {
  if (buffer.empty())
    return input;

  float output = buffer[index];
  filterStore = (output * (1.0f - damp)) + (filterStore * damp);

  buffer[index] = input + (filterStore * feedback);

  index++;
  if (index >= buffer.size())
    index = 0;

  return output;
}

void AllPassFilter::init(size_t size) {
  buffer.resize(size, 0.0f);
  index = 0;
}

float AllPassFilter::process(float input) {
  if (buffer.empty())
    return input;

  float bufOut = buffer[index];
  float output = -input + bufOut;

  buffer[index] = input + (bufOut * feedback);

  index++;
  if (index >= buffer.size())
    index = 0;

  return output;
}

// --- PlateReverb Implementation ---

void PlateReverb::init(int sampleRate) {
  float scale = (float)sampleRate / 44100.0f;

  // Input Diffusers (Decorrelators)
  inputDiffuser[0].init((size_t)(142 * scale));
  inputDiffuser[0].feedback = 0.75f;
  inputDiffuser[1].init((size_t)(107 * scale));
  inputDiffuser[1].feedback = 0.75f;

  // Tank Diffusers (Decay Diffusers)
  decayDiffuser[0].init((size_t)(379 * scale));
  decayDiffuser[0].feedback = 0.625f;
  decayDiffuser[1].init((size_t)(277 * scale));
  decayDiffuser[1].feedback = 0.625f;

  // Tank Delays (simulated via Comb with high feedback/damp control)
  tankComb[0].init((size_t)(4453 * scale));
  tankComb[0].feedback = 0.5f; // Initial feedback
  tankComb[1].init((size_t)(3720 * scale));
  tankComb[1].feedback = 0.5f;

  tankAllPass[0].init((size_t)(1800 * scale));
  tankAllPass[0].feedback = 0.5f;
  tankAllPass[1].init((size_t)(2656 * scale));
  tankAllPass[1].feedback = 0.5f;

  initialized = true;
  decay = 0.5f;
}

void PlateReverb::processStereo(float *buffer, size_t frameCount) {
  if (wet <= 0.001f || !initialized)
    return;

  // Use CombFilters as pure delays for the tank (no internal feedback)
  tankComb[0].feedback = 0.0f;
  tankComb[1].feedback = 0.0f;

  // Decay factor controls the cross-feedback gain directly
  float loopDecay = decay;

  for (size_t i = 0; i < frameCount; ++i) {
    float in = (buffer[i * 2] + buffer[i * 2 + 1]) * 0.5f;

    // Input Diffusion Chain
    float diff1 = inputDiffuser[0].process(in);
    float diff2 = inputDiffuser[1].process(diff1);

    // Dattorro-style Tank Cross-Coupling
    // We use the PREVIOUS output of the delay lines for cross-feedback.
    // filterStore contains the last output sample from the delay.
    float feedbackL = tankComb[1].filterStore * loopDecay;
    float feedbackR = tankComb[0].filterStore * loopDecay;

    // Left Tank Path
    float tankInL = diff2 + feedbackL;
    float apL = decayDiffuser[0].process(tankInL); // Decorrelate
    float delayL = tankComb[0].process(apL);       // Delay
    float tankL =
        tankAllPass[0].process(delayL); // More dispersion (output tap)

    // Right Tank Path
    float tankInR = diff2 + feedbackR;
    float apR = decayDiffuser[1].process(tankInR);
    float delayR = tankComb[1].process(apR);
    float tankR = tankAllPass[1].process(delayR);

    // Output Taps
    float outL = tankL;
    float outR = tankR;

    float wetScale = wet * 0.6f;
    buffer[i * 2] += outL * wetScale;
    buffer[i * 2 + 1] += outR * wetScale;
  }
}

void PlateReverb::setMix(float mix) { wet = mix; }

void PlateReverb::setDecay(float decayTime) {
  decay = decayTime;
  if (decay < 0.1f)
    decay = 0.1f;
  if (decay > 0.95f)
    decay = 0.95f; // Prevent explosion
}

// --- SoftKneeCompressor Implementation ---

void SoftKneeCompressor::init(int rate) { sampleRate = rate; }

void SoftKneeCompressor::processStereo(float *buffer, size_t frameCount) {
  if (!enabled)
    return;

  float alphaA = std::exp(-1.0f / (attack * sampleRate));
  float alphaR = std::exp(-1.0f / (release * sampleRate));
  float kneeHalf = kneeWidthDb / 2.0f;

  for (size_t i = 0; i < frameCount; ++i) {
    float l = buffer[i * 2];
    float r = buffer[i * 2 + 1];

    // RMS Detection (Approximate)
    float power = (l * l + r * r) * 0.5f;
    float inputLevel = std::sqrt(power);

    // Envelope follower
    if (inputLevel > envelope) {
      envelope = alphaA * envelope + (1.0f - alphaA) * inputLevel;
    } else {
      envelope = alphaR * envelope + (1.0f - alphaR) * inputLevel;
    }

    // Gain calculation
    float gain = 1.0f;
    float envDb = (envelope > 1e-6f) ? 20.0f * std::log10(envelope) : -120.0f;

    // Soft Knee Logic
    float slope = 1.0f - (1.0f / ratio);
    float over = envDb - thresholdDb;

    if (over > kneeHalf) {
      // Far above knee -> full compression
      float gainReduction = over * slope;
      gain = std::pow(10.0f, -gainReduction / 20.0f);
    } else if (over > -kneeHalf) {
      // In knee range -> interpolated compression
      float x = (over + kneeHalf) / kneeWidthDb; // 0..1 in knee
      float gainReduction =
          (0.5f * slope * x * x * kneeWidthDb); // Quadratic interpolation
      gain = std::pow(10.0f, -gainReduction / 20.0f);
    }

    // Apply gain
    buffer[i * 2] *= gain;
    buffer[i * 2 + 1] *= gain;
  }
}

void SoftKneeCompressor::setParams(float threshold, float r, float att,
                                   float rel) {
  thresholdDb = threshold;
  ratio = r;
  attack = att;
  release = rel;
  enabled = true;
}

namespace {
long long nowMicros() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

long long framesToChartMicros(int64_t frames, int sampleRate,
                              int playbackRatePercent) {
  if (sampleRate <= 0) {
    sampleRate = 44100;
  }
  const int ratePercent = playbackRatePercent > 0 ? playbackRatePercent : 100;
#if defined(__SIZEOF_INT128__)
  const __int128 result =
      static_cast<__int128>(frames) * 1000000 * ratePercent / sampleRate / 100;
  return static_cast<long long>(std::clamp(
      result, static_cast<__int128>(std::numeric_limits<long long>::min()),
      static_cast<__int128>(std::numeric_limits<long long>::max())));
#else
  const long double result = static_cast<long double>(frames) * 1000000.0L *
                             ratePercent / sampleRate / 100.0L;
  return static_cast<long long>(std::clamp(
      result, static_cast<long double>(std::numeric_limits<long long>::min()),
      static_cast<long double>(std::numeric_limits<long long>::max())));
#endif
}

long long addMicrosClamped(long long lhs, long long rhs) {
  if (rhs > 0 && lhs > std::numeric_limits<long long>::max() - rhs) {
    return std::numeric_limits<long long>::max();
  }
  if (rhs < 0 && lhs < std::numeric_limits<long long>::min() - rhs) {
    return std::numeric_limits<long long>::min();
  }
  return lhs + rhs;
}

struct AudioClockAnchor {
  long long micros;
  long long wallMicros;
  long long endMicros;
  int ratePercent;
  long long baseMicros = 0;
  bool nativeHistory = false;
  std::optional<long long> presentationMicros;
};

bool acquireAudioClockAnchorWriter(UserData *userData, bool mayWait) {
  // The render callback passes false: its publication path never waits and
  // performs only atomic operations.
  if (!mayWait) {
    return !userData->audioClockAnchorWriter->test_and_set(
        std::memory_order_acquire);
  }
  while (userData->audioClockAnchorWriter->test_and_set(
      std::memory_order_acquire)) {
    std::this_thread::yield();
  }
  return true;
}

void publishAudioClockAnchor(UserData *userData, AudioClockAnchor anchor,
                             bool mayWait,
                             std::optional<long long> nativeWallEndMicros = {},
                             std::optional<std::uint64_t> timelineGeneration = {}) {
  if (!acquireAudioClockAnchorWriter(userData, mayWait)) {
    return;
  }
  if (timelineGeneration &&
      ((*timelineGeneration & 1U) != 0 ||
       *timelineGeneration != userData->audioClockTimelineGeneration.load(
                                  std::memory_order_acquire))) {
    userData->audioClockAnchorWriter->clear(std::memory_order_release);
    return;
  }

  // Odd generations are in flight; even generations are complete. The final
  // release pairs with the reader's acquire before it accepts the tuple.
  userData->audioClockAnchorSequence->fetch_add(1, std::memory_order_acq_rel);
  userData->audioClockAnchorMicros->store(anchor.micros,
                                          std::memory_order_relaxed);
  userData->audioClockAnchorWallMicros->store(anchor.wallMicros,
                                              std::memory_order_relaxed);
  userData->audioClockAnchorEndMicros->store(anchor.endMicros,
                                             std::memory_order_relaxed);
  userData->audioClockAnchorRatePercent->store(anchor.ratePercent,
                                               std::memory_order_relaxed);
  if (nativeWallEndMicros) {
    const auto count = userData->audioPresentationSegmentCount.load(
        std::memory_order_relaxed);
    auto &segment = userData->audioPresentationHistory[
        count % kAudioPresentationHistoryCapacity];
    segment.micros.store(anchor.micros, std::memory_order_relaxed);
    segment.wallMicros.store(anchor.wallMicros, std::memory_order_relaxed);
    segment.endMicros.store(anchor.endMicros, std::memory_order_relaxed);
    segment.wallEndMicros.store(*nativeWallEndMicros, std::memory_order_relaxed);
    segment.ratePercent.store(anchor.ratePercent, std::memory_order_relaxed);
    userData->audioPresentationSegmentCount.store(count + 1,
                                                  std::memory_order_relaxed);
  } else {
    userData->audioPresentationSegmentCount.store(0, std::memory_order_relaxed);
  }
  userData->audioClockAnchorSequence->fetch_add(1, std::memory_order_release);
  userData->audioClockAnchorWriter->clear(std::memory_order_release);
}

AudioClockAnchor readAudioClockAnchor(
    const UserData &userData, std::optional<long long> steadyMicros = {}) {
  for (;;) {
    const auto timelineBefore = userData.audioClockTimelineGeneration.load(
        std::memory_order_acquire);
    const std::uint64_t generationBefore =
        userData.audioClockAnchorSequence->load(std::memory_order_acquire);
    if ((generationBefore & 1U) != 0 || (timelineBefore & 1U) != 0) {
      std::this_thread::yield();
      continue;
    }

    AudioClockAnchor anchor{
        .micros =
            userData.audioClockAnchorMicros->load(std::memory_order_relaxed),
        .wallMicros = userData.audioClockAnchorWallMicros->load(
            std::memory_order_relaxed),
        .endMicros =
            userData.audioClockAnchorEndMicros->load(std::memory_order_relaxed),
        .ratePercent = userData.audioClockAnchorRatePercent->load(
            std::memory_order_relaxed),
        .baseMicros = userData.audioClockBaseMicros->load(std::memory_order_relaxed),
    };
    const auto count = userData.audioPresentationSegmentCount.load(
        std::memory_order_relaxed);
    anchor.nativeHistory = count > 0;
    if (steadyMicros && count > 0) {
      const auto retained = std::min<std::uint64_t>(
          count, kAudioPresentationHistoryCapacity);
      for (std::uint64_t offset = 0; offset < retained; ++offset) {
        const auto &segment = userData.audioPresentationHistory[
            (count - 1 - offset) % kAudioPresentationHistoryCapacity];
        const auto wall = segment.wallMicros.load(std::memory_order_relaxed);
        // Before the first native segment, preserve the age of startup input.
        // Once history wraps, older input has no trustworthy retained mapping.
        if (*steadyMicros < wall &&
            !(offset + 1 == count && count <= kAudioPresentationHistoryCapacity)) {
          continue;
        }
        const auto end = segment.endMicros.load(std::memory_order_relaxed);
        if (*steadyMicros >= segment.wallEndMicros.load(std::memory_order_relaxed)) {
          anchor.presentationMicros = end;
        } else {
          const audio::PlaybackRate rate{
              .percent = segment.ratePercent.load(std::memory_order_relaxed)};
          anchor.presentationMicros = std::min(end, addMicrosClamped(
              segment.micros.load(std::memory_order_relaxed),
              rate.chartMicrosFromReal(*steadyMicros - wall)));
        }
        break;
      }
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    const std::uint64_t generationAfter =
        userData.audioClockAnchorSequence->load(std::memory_order_acquire);
    if (generationBefore == generationAfter &&
        timelineBefore == userData.audioClockTimelineGeneration.load(
                              std::memory_order_acquire)) {
      return anchor;
    }
  }
}

long long beginAudioClockBuffer(UserData *userData, ma_uint32 frameCount,
                                int sampleRate, int playbackRatePercent,
                                std::int64_t &outputStartFrame) {
  const auto timelineGeneration = userData->audioClockTimelineGeneration.load(
      std::memory_order_acquire);
  const int64_t startFrame = userData->audioClockFrameCursor->fetch_add(
      frameCount, std::memory_order_acq_rel);
  const long long baseMicros =
      userData->audioClockBaseMicros->load(std::memory_order_acquire);
  outputStartFrame = audio::frame_timing::difference(
      audio::frame_timing::at(baseMicros, sampleRate, playbackRatePercent), -startFrame);
  const long long bufferStartMicros =
      addMicrosClamped(baseMicros, framesToChartMicros(startFrame, sampleRate,
                                                       playbackRatePercent));
  const long long bufferEndMicros = addMicrosClamped(
      baseMicros, framesToChartMicros(startFrame + frameCount, sampleRate,
                                      playbackRatePercent));

  const bool nativeTiming = userData->pendingRenderTiming.outputTimestampKnown &&
                            userData->pendingRenderTiming.outputSteadyMicros > 0;
  const auto fallbackMicros = userData->pendingRenderTiming.fallbackSteadyMicros;
  const auto wallMicros = nativeTiming
      ? userData->pendingRenderTiming.outputSteadyMicros
      : fallbackMicros > 0 ? fallbackMicros : nowMicros();
  publishAudioClockAnchor(userData,
                          {.micros = bufferStartMicros,
                           .wallMicros = wallMicros,
                           .endMicros = bufferEndMicros,
                           .ratePercent = playbackRatePercent},
                          false,
                          nativeTiming ? std::optional<long long>(addMicrosClamped(
                              wallMicros, framesToChartMicros(frameCount, sampleRate, 100)))
                                       : std::nullopt,
                          timelineGeneration);
  return bufferStartMicros;
}

template <bool Additive, typename Sample>
void fillSilence(Sample *pOutput, ma_uint32 frameCount, int outputChannels) {
  if constexpr (!Additive)
    std::fill_n(pOutput, static_cast<size_t>(frameCount) * outputChannels, Sample{0});
}

// Mixing logic extracted to be backend-agnostic
template <typename Sample, bool Additive>
void mixAudio(Sample *pOutput, ma_uint32 frameCount, int outputChannels,
              UserData *userData) {
  if (userData == nullptr || userData->callbackState == nullptr) {
    return;
  }

  const audio::RenderTiming timing = userData->pendingRenderTiming;
  userData->pendingRenderTiming = {};
  if (frameCount == 0 || outputChannels != 2 || pOutput == nullptr) {
    return;
  }
  AudioCallbackState &state = *userData->callbackState;
  audio::playback::DrainRealtimeCommands(state, true);
  audio::playback::DrainCommands(state);

  if (userData->applicationSuspended.load(std::memory_order_acquire)) {
    fillSilence<Additive>(pOutput, frameCount, outputChannels);
    if constexpr (Additive)
      userData->outputMeter.pushSilence(frameCount, outputChannels,
          userData->sampleRate->load(std::memory_order_relaxed));
    return;
  }

  const bool monoAudio = userData->monoAudio &&
      userData->monoAudio->load(std::memory_order_acquire);
  const bool clockRunning = userData->stopwatch->isRunning();
  if (!clockRunning && state.playingSoundCount == 0) {
    fillSilence<Additive>(pOutput, frameCount, outputChannels);
    if constexpr (Additive)
      userData->outputMeter.pushSilence(frameCount, outputChannels,
          userData->sampleRate->load(std::memory_order_relaxed));
    return;
  }

  int sampleRate = userData->sampleRate ? userData->sampleRate->load() : 44100;
  if (sampleRate <= 0) {
    sampleRate = 44100;
  }
  const int playbackRatePercent =
      userData->playbackRatePercent
          ? userData->playbackRatePercent->load(std::memory_order_acquire)
          : 100;

  long long bufferStartMicros = 0;
  std::int64_t bufferStartFrame = 0;
  const audio::playback::MixScope mixScope =
      clockRunning ? audio::playback::MixScope::AllBuses
                   : audio::playback::MixScope::SystemOnly;
  if (clockRunning) {
    userData->pendingRenderTiming = timing;
    bufferStartMicros = beginAudioClockBuffer(
        userData, frameCount, sampleRate, playbackRatePercent, bufferStartFrame);
    userData->pendingRenderTiming = {};
  }

  // Scratch storage is allocated before stream startup. Even a native route
  // with an unusually large callback is rendered completely in bounded chunks.
  const auto scratchFrames = static_cast<ma_uint32>(userData->mixBuffer->size() / 2);
  if (scratchFrames == 0) {
    fillSilence<Additive>(pOutput, frameCount, outputChannels);
    if constexpr (Additive)
      userData->outputMeter.pushSilence(frameCount, outputChannels,
          userData->sampleRate->load(std::memory_order_relaxed));
    return;
  }
  for (ma_uint32 offset = 0; offset < frameCount;) {
    const ma_uint32 chunkFrames = std::min(scratchFrames, frameCount - offset);
    if (clockRunning) {
      audio::playback::ActivateScheduledSounds(state, bufferStartMicros,
          sampleRate, chunkFrames, playbackRatePercent, offset, bufferStartFrame);
    }
    if (state.playingSoundCount == 0 && !state.scheduledMixPending) {
      fillSilence<Additive>(pOutput +
                      static_cast<size_t>(offset) * outputChannels,
                  chunkFrames, outputChannels);
      if constexpr (Additive)
        userData->outputMeter.pushSilence(chunkFrames, outputChannels, sampleRate);
      offset += chunkFrames;
      continue;
    }
    const size_t requiredSamples = static_cast<size_t>(chunkFrames) * outputChannels;
    float *mixBuffer;
    if constexpr (std::is_same_v<Sample, float> && !Additive)
      mixBuffer = pOutput + static_cast<size_t>(offset) * outputChannels;
    else
      mixBuffer = userData->mixBuffer->data();
    std::fill_n(mixBuffer, requiredSamples, 0.0f);

    const float bgmGain = userData->bgmGain
                              ? userData->bgmGain->load(std::memory_order_acquire)
                              : 1.0f;
    const float keysoundGain =
        userData->keysoundGain
            ? userData->keysoundGain->load(std::memory_order_acquire)
            : 1.0f;
    audio::playback::MixActiveSounds(
        state, std::span<float>(mixBuffer, requiredSamples), chunkFrames,
        outputChannels, bgmGain, keysoundGain, playbackRatePercent, mixScope,
        userData->menuSfxGain ? userData->menuSfxGain->load(std::memory_order_acquire) : 1.0F,
        userData->gameplaySfxGain ? userData->gameplaySfxGain->load(std::memory_order_acquire) : 1.0F);

    // Apply Effects
    if (userData->bassFilter) {
      userData->bassFilter->processStereo(mixBuffer, chunkFrames);
    }
    if (userData->trebleFilter) {
      userData->trebleFilter->processStereo(mixBuffer, chunkFrames);
    }

    if (userData->reverb && userData->reverb->initialized) {
      userData->reverb->processStereo(mixBuffer, chunkFrames);
    }

    if (userData->compressor && userData->compressor->enabled) {
      userData->compressor->processStereo(mixBuffer, chunkFrames);
    }

    // Fold after effects so stereo reverb cannot reintroduce channel separation.
    if (monoAudio) {
      for (size_t i = 0; i < requiredSamples; i += 2) {
        const float mono = (mixBuffer[i] + mixBuffer[i + 1]) * 0.5f;
        mixBuffer[i] = mixBuffer[i + 1] = mono;
      }
    }

    // The primary float submix renders directly into the output graph's
    // buffer. Only an audible secondary submix needs an addition pass.
    Sample *outPtr = pOutput + static_cast<size_t>(offset) * outputChannels;
    if constexpr (Additive) {
      userData->outputMeter.push(mixBuffer, chunkFrames, outputChannels, sampleRate);
      for (size_t i = 0; i < requiredSamples; ++i) outPtr[i] += mixBuffer[i];
    } else if constexpr (!std::is_same_v<Sample, float>) {
      for (size_t i = 0; i < requiredSamples; ++i)
        outPtr[i] = static_cast<Sample>(
            std::clamp(mixBuffer[i], -1.0F, 1.0F) * 32767.0F);
    }
    offset += chunkFrames;
  }
}

} // namespace

class ConfigurableBackendLifecycle final
    : public audio::playback::IBackendLifecycle {
public:
  explicit ConfigurableBackendLifecycle(std::unique_ptr<audio::IBackend> backend)
      : backend_(std::move(backend)) {}

  audio::playback::BackendStateObservation observeState() const override {
    if (!backend_) {
      return {.state = audio::playback::BackendRunState::Unknown,
              .diagnostic = "Audio stream is unavailable"};
    }
    return backend_->observeState();
  }

  int outputSampleRate() const override {
    return backend_ == nullptr
               ? 0
               : static_cast<int>(backend_->runtimeState().effectiveSampleRate);
  }

  audio::playback::BackendOperationResult stopAndDrain() override {
    std::string error;
    return {.success = backend_ != nullptr && backend_->stop(error),
            .diagnostic = std::move(error)};
  }

  audio::playback::BackendOperationResult start() override {
    std::string error;
    return {.success = backend_ != nullptr && backend_->start(error),
            .diagnostic = std::move(error)};
  }

  [[nodiscard]] std::optional<bool> outputIsBluetooth(bool refresh) const {
    return backend_ ? backend_->outputIsBluetooth(refresh) : std::nullopt;
  }

  [[nodiscard]] audio::RuntimeState runtimeState() const {
    return backend_ == nullptr ? audio::RuntimeState{}
                               : backend_->runtimeState();
  }

private:
  std::unique_ptr<audio::IBackend> backend_;
};

template <typename Sample, bool Additive = false>
void configurableBackendRender(void *output, std::uint32_t frameCount,
                               int outputChannels, void *userData) {
  mixAudio<Sample, Additive>(static_cast<Sample *>(output), static_cast<ma_uint32>(frameCount), outputChannels,
           static_cast<UserData *>(userData));
  if (!Additive && output && frameCount && outputChannels == 2 && userData) {
    auto &data = *static_cast<UserData *>(userData);
    data.outputMeter.push(static_cast<const Sample *>(output), frameCount,
                          outputChannels, data.sampleRate->load(std::memory_order_relaxed));
  }
}

audio::RenderCallback renderCallbackFor(audio::RenderFormat format) {
  switch (format) {
  case audio::RenderFormat::Float32: return configurableBackendRender<float>;
  case audio::RenderFormat::Float32Additive: return configurableBackendRender<float, true>;
  default: return configurableBackendRender<short>;
  }
}

void configurableBackendTiming(audio::RenderTiming timing, void *userData) {
  static_cast<UserData *>(userData)->pendingRenderTiming = timing;
}

// AudioWrapper Implementation

void AudioWrapper::initializeUserData() {
  mixBuffer.resize(4096 * 2);
  userData.callbackState = &callbackState;
  userData.sampleRate = &currentSampleRate;
  userData.audioClockBaseMicros = &audioClockBaseMicros;
  userData.audioClockFrameCursor = &audioClockFrameCursor;
  userData.audioClockAnchorMicros = &audioClockAnchorMicros;
  userData.audioClockAnchorWallMicros = &audioClockAnchorWallMicros;
  userData.audioClockAnchorEndMicros = &audioClockAnchorEndMicros;
  userData.audioClockAnchorRatePercent = &audioClockAnchorRatePercent;
  userData.audioClockAnchorSequence = &audioClockAnchorSequence;
  userData.audioClockAnchorWriter = &audioClockAnchorWriter;
  userData.playbackRatePercent = &playbackRatePercent;
  userData.bgmGain = &bgmGain;
  userData.keysoundGain = &keysoundGain;
  userData.menuSfxGain = &menuSfxGain;
  userData.gameplaySfxGain = &gameplaySfxGain;
  userData.monoAudio = &monoAudio;
  userData.stopwatch = stopwatch;
  userData.mixBuffer = &mixBuffer;
  userData.bassFilter = &bassFilter;
  userData.trebleFilter = &trebleFilter;
  userData.reverb = &reverb;
  userData.compressor = &compressor;
}

void AudioWrapper::invalidateNativePresentationHistory() {
  // Called only with the backend confirmed stopped, before restarting it.
  if (userData.audioPresentationSegmentCount.load(std::memory_order_acquire) == 0) {
    return;
  }
  const auto position = getTimeMicros();
  userData.audioClockTimelineGeneration.fetch_add(1, std::memory_order_acq_rel);
  publishAudioClockAnchor(&userData,
                          {.micros = position,
                           .wallMicros = 0,
                           .endMicros = position,
                           .ratePercent = playbackRatePercent.load(std::memory_order_acquire)},
                          true);
  userData.audioClockTimelineGeneration.fetch_add(1, std::memory_order_release);
  audioClockPublishedMicros.store(position, std::memory_order_release);
}

void AudioWrapper::startBackendAfterConstruction() {
  const auto started = startDevice();
  if (!started.success) {
    SDL_LogError(SDL_LOG_CATEGORY_AUDIO, "Audio startup failed: %s",
                 started.diagnostic.c_str());
  }
}

AudioWrapper::AudioWrapper(Stopwatch *stopwatch)
    : AudioWrapper(stopwatch, audio::CreatePlatformBackendFactory()) {}

AudioWrapper::AudioWrapper(
    Stopwatch *stopwatch,
    std::unique_ptr<audio::IBackendFactory> injectedFactory)
    : backendFactory(std::move(injectedFactory)), stopwatch(stopwatch) {
  initializeUserData();

  std::string openError;
  auto opened = backendFactory != nullptr
                    ? backendFactory->open({},
                        renderCallbackFor(backendFactory->renderFormat()),
                                           &userData, openError)
                    : nullptr;
  if (!opened) {
    throw std::runtime_error(openError.empty()
                                 ? "Failed to initialize audio backend"
                                 : std::move(openError));
  }
  opened->setRenderTimingCallback(configurableBackendTiming, &userData);
  runtimeState_ = opened->runtimeState();
  backend =
      std::make_unique<ConfigurableBackendLifecycle>(std::move(opened));

  startBackendAfterConstruction();

  // //
  // setBassBoost(3.0f);   // Warmth
  // setTrebleBoost(3.0f); // Clarity

  // // Plate Reverb: Richer, denser tail
  // reverb.setDecay(0.6f); // ~1.5s decay time
  // setReverbMix(0.4f);    // Wets the mix without drowning transients

  // // Soft Knee Compressor: Transparent glue
  // // Threshold -8dB (RMS), Ratio 2.5:1, Attack 30ms (let transients pass),
  // // Release 150ms
  // compressor.setParams(-8.0f, 2.5f, 0.03f, 0.15f);
}

AudioWrapper::AudioWrapper(
    Stopwatch *stopwatch,
    std::unique_ptr<audio::playback::IBackendLifecycle> injectedBackend)
    : backend(std::move(injectedBackend)), stopwatch(stopwatch) {
  initializeUserData();
  startBackendAfterConstruction();
  runtimeState_.request = {};
  runtimeState_.effectiveSampleRate = static_cast<std::uint32_t>(
      std::max(0, backend != nullptr ? backend->outputSampleRate() : 0));
}

AudioWrapper::~AudioWrapper() {
  const auto unloaded = unloadSounds();
  if (!unloaded.success) {
    SDL_LogCritical(SDL_LOG_CATEGORY_AUDIO,
                    "Audio shutdown could not confirm callback drain: %s",
                    unloaded.diagnostic.c_str());
    std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
    closeRealtimeSoundGateAndWait();
    std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);
    std::lock_guard<std::mutex> commandLock(audioCommandMutex);
    backend.reset();
    backendState.store(audio::playback::BackendRunState::Stopped,
                       std::memory_order_release);
    clearCallbackState();
    soundDataList.clear();
    soundDataIndexMap.clear();
    skinSounds.clear();
    retiredSkinSounds.clear();
    skinSoundDecodedBytes = 0;
  }
}

long long AudioWrapper::getTimeMicros() const {
  if (audioClockFrozen.load(std::memory_order_acquire)) {
    return audioClockFrozenMicros.load(std::memory_order_relaxed);
  }
  const auto wallNow = nowMicros();
  const AudioClockAnchor anchor = readAudioClockAnchor(userData, wallNow);
  const bool clockRunning = stopwatch->isRunning();

  if (audioClockFrozen.load(std::memory_order_acquire)) {
    return audioClockFrozenMicros.load(std::memory_order_relaxed);
  }

  if (anchor.wallMicros <= 0 || !clockRunning) {
    audioClockPublishedMicros.store(anchor.micros, std::memory_order_release);
    return anchor.micros;
  }

  const audio::PlaybackRate rate{.percent = anchor.ratePercent};
  const long long wallDeltaMicros = wallNow - anchor.wallMicros;
  long long interpolatedMicros = anchor.nativeHistory
      ? anchor.presentationMicros.value_or(
            audioClockPublishedMicros.load(std::memory_order_acquire))
      : addMicrosClamped(anchor.micros, rate.chartMicrosFromReal(wallDeltaMicros));
  if (anchor.endMicros >= anchor.micros &&
      interpolatedMicros > anchor.endMicros) {
    interpolatedMicros = anchor.endMicros;
  }
  if (interpolatedMicros < anchor.baseMicros) {
    interpolatedMicros = anchor.baseMicros;
  }
  audioClockPublishedMicros.store(interpolatedMicros,
                                  std::memory_order_release);
  return interpolatedMicros;
}

std::optional<long long> AudioWrapper::songTimeMicrosAtSteadyMicros(
    long long steadyMicros) const noexcept {
  const AudioClockAnchor anchor = readAudioClockAnchor(userData, steadyMicros);
  if (anchor.nativeHistory) {
    return anchor.presentationMicros;
  }
  if (anchor.wallMicros <= 0 || anchor.ratePercent <= 0) {
    return std::nullopt;
  }
  const audio::PlaybackRate rate{.percent = anchor.ratePercent};
  if (!rate.valid()) {
    return std::nullopt;
  }
  const long long interpolatedMicros = addMicrosClamped(
      anchor.micros,
      rate.chartMicrosFromReal(steadyMicros - anchor.wallMicros));
  if (anchor.endMicros >= anchor.micros &&
      interpolatedMicros > anchor.endMicros) {
    return anchor.endMicros;
  }
  return interpolatedMicros;
}

void AudioWrapper::pauseClock() {
  std::lock_guard<std::mutex> lock(audioCommandMutex);
  if (audioClockFrozen.load(std::memory_order_acquire)) return;
  const auto position = getTimeMicros();
  audioClockFrozenMicros.store(position, std::memory_order_relaxed);
  audioClockFrozen.store(true, std::memory_order_release);
  stopwatch->pause();
  // PCM and scheduled events have already advanced to the generated cursor.
  // Keep that cursor and the timestamps of audio still queued for output.
}

void AudioWrapper::resumeClock() {
  std::lock_guard<std::mutex> lock(audioCommandMutex);
  stopwatch->resume();
  audioClockFrozen.store(false, std::memory_order_release);
}

void AudioWrapper::seekClock(long long micros) {
  std::lock_guard<std::mutex> lock(audioCommandMutex);
  const long long wallMicros = nowMicros();
  userData.audioClockTimelineGeneration.fetch_add(1, std::memory_order_acq_rel);
  audioClockBaseMicros.store(micros, std::memory_order_release);
  audioClockFrameCursor.store(0, std::memory_order_release);
  publishAudioClockAnchor(
      &userData,
      {.micros = micros,
       .wallMicros = wallMicros,
       .endMicros = micros,
       .ratePercent = playbackRatePercent.load(std::memory_order_acquire)},
      true);
  userData.audioClockTimelineGeneration.fetch_add(1, std::memory_order_release);
  audioClockPublishedMicros.store(micros, std::memory_order_release);
  audioClockFrozen.store(false, std::memory_order_release);
}

bool AudioWrapper::setPlaybackRate(audio::PlaybackRate rate,
                                   std::string &errorMessage) {
  errorMessage.clear();
  if (rate.mode == audio::PlaybackMode::TimeStretch) {
    errorMessage = "TimeStretch playback mode is not supported";
    return false;
  }
  if (!rate.valid()) {
    errorMessage =
        "Playback rate must be 50%-200% in five-percent PitchShift steps";
    return false;
  }

  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  if (backend == nullptr) {
    backendState.store(audio::playback::BackendRunState::Unknown,
                       std::memory_order_release);
    errorMessage = "Audio backend is unavailable for playback-rate mutation";
    return false;
  }
  const auto observed = backend->observeState();
  backendState.store(observed.state, std::memory_order_release);
  if (!audio::playback::CanMutateCallbackStateDirectly(observed.state)) {
    errorMessage = "Audio playback must be stopped before changing playback "
                   "rate";
    if (!observed.diagnostic.empty()) {
      errorMessage += ": " + observed.diagnostic;
    }
    return false;
  }
  closeRealtimeSoundGateAndWait();

  std::lock_guard<std::mutex> commandLock(audioCommandMutex);
  const long long rebasedMicros =
      stopwatch->isRunning() || audioClockFrozen.load(std::memory_order_acquire)
          ? getTimeMicros()
          : audioClockPublishedMicros.load(std::memory_order_acquire);
  const long long wallMicros = nowMicros();
  userData.audioClockTimelineGeneration.fetch_add(1, std::memory_order_acq_rel);
  audioClockBaseMicros.store(rebasedMicros, std::memory_order_release);
  audioClockFrameCursor.store(0, std::memory_order_release);
  playbackRatePercent.store(rate.percent, std::memory_order_release);
  publishAudioClockAnchor(&userData,
                          {.micros = rebasedMicros,
                           .wallMicros = wallMicros,
                           .endMicros = rebasedMicros,
                           .ratePercent = rate.percent},
                          true);
  userData.audioClockTimelineGeneration.fetch_add(1, std::memory_order_release);
  audioClockPublishedMicros.store(rebasedMicros, std::memory_order_release);
  audioClockFrozen.store(false, std::memory_order_release);
  return true;
}

audio::PlaybackRate AudioWrapper::playbackRate() const {
  return {.percent = playbackRatePercent.load(std::memory_order_acquire),
          .mode = audio::PlaybackMode::PitchShift};
}

std::shared_ptr<const audio::DecodedAssetCache::DecodedSound>
AudioWrapper::decodedSoundSnapshot(const path_t &path) const {
  std::lock_guard lock(soundDataListMutex);
  const auto found = soundDataIndexMap.find(path);
  if (found == soundDataIndexMap.end()) return {};
  const auto &sound = soundDataList[found->second];
  if (!sound || sound->retired.load(std::memory_order_acquire) ||
      sound->channels <= 0 || sound->sourceSampleRate <= 0) return {};
  auto snapshot = std::make_shared<audio::DecodedAssetCache::DecodedSound>();
  snapshot->pcm = sound->sourceData;
  snapshot->originalPcm = sound->sourceIsOriginal;
  snapshot->durationFrames = sound->durationFrameCount;
  snapshot->durationSampleRate = sound->durationSampleRate;
  snapshot->info.channels = sound->channels;
  snapshot->info.samplerate = sound->sourceSampleRate;
  snapshot->info.frames = sound->sourceFrameCount;
  snapshot->RememberPreparedOutput(currentSampleRate.load(std::memory_order_acquire),
                                   sound->outputData);
  return snapshot;
}

void AudioWrapper::setDecodedAssetCache(
    std::shared_ptr<audio::DecodedAssetCache> cache) {
  std::shared_ptr<audio::DecodedAssetCache> previous;
  {
    std::lock_guard lock(soundDataListMutex);
    previous = std::exchange(decodedAssetCache, std::move(cache));
  }
}

bool AudioWrapper::hasCachedDecodedAsset(const path_t &path) const {
  std::shared_ptr<audio::DecodedAssetCache> cache;
  {
    std::lock_guard lock(soundDataListMutex);
    cache = decodedAssetCache;
  }
  return cache && cache->Contains(std::filesystem::path(path));
}

std::shared_ptr<audio::DecodedAssetCache> AudioWrapper::decodedAssetCacheSnapshot() const {
  std::lock_guard lock(soundDataListMutex);
  return decodedAssetCache;
}

bool AudioWrapper::loadPreparedSound(
    const path_t &path, const audio::DecodedAssetCache::DecodedSound &sound,
    std::atomic<bool> &isCancelled, bool monophonic) {
  return loadDecodedSound(path, sound.pcm, sound.info.channels,
                           sound.info.samplerate, isCancelled, &sound, monophonic);
}

bool AudioWrapper::loadSoundGroup(const path_t &path, const std::vector<path_t> &layers,
                                   std::atomic<bool> &isCancelled) {
  std::lock_guard lock(soundDataListMutex);
  if (isCancelled) return false;
  if (soundDataIndexMap.contains(path)) return true;
  auto group = std::make_shared<SoundData>();
  for (const auto &key : layers) {
    const auto found = soundDataIndexMap.find(key);
    if (found == soundDataIndexMap.end()) continue;
    const auto &sound = soundDataList[found->second];
    if (!sound->layers.empty()) return false;
    group->layers.push_back(sound);
    group->outputFrameCount = std::max(group->outputFrameCount, sound->outputFrameCount);
  }
  if (group->layers.empty()) return false;
  soundDataIndexMap[path] = soundDataList.size();
  soundDataList.push_back(std::move(group));
  return true;
}

bool AudioWrapper::loadSound(const path_t &path,
                             std::atomic<bool> &isCancelled,
                             const NativeSoundConsumer &consumeNative, bool retainSource) {
  audio::AudioPreparationScope preparation(isCancelled, currentSampleRate.load());
  std::shared_ptr<audio::DecodedAssetCache> cache;
  {
    std::lock_guard lock(soundDataListMutex);
    cache = decodedAssetCache;
    if (soundDataIndexMap.contains(path) && !consumeNative) return true;
  }
  std::shared_ptr<const audio::DecodedAssetCache::DecodedSound> sound;
  if (cache) {
    sound = cache->Load(std::filesystem::path(path), isCancelled, {}, nullptr,
                        nullptr, bool(consumeNative));
  } else {
    auto decoded = std::make_shared<audio::DecodedAssetCache::DecodedSound>();
    std::vector<short> pcm;
    if (!decodeAudioToPCM(path, pcm, decoded->info, isCancelled)) return false;
    decoded->pcm = std::move(pcm);
    sound = std::move(decoded);
  }
  if (!sound || !preparation.reserve(sound->pcm.size(), sound->info.channels,
                                      sound->info.samplerate)) return false;
  const bool loaded = (!consumeNative || consumeNative(sound)) &&
      (!retainSource || loadPreparedSound(path, *sound, isCancelled));
  if (cache) cache->ReleaseNativePcm(std::filesystem::path(path), sound);
  return loaded;
}

bool AudioWrapper::loadSoundFromMemory(const path_t &path,
                                       std::vector<unsigned char> bytes,
                                       std::atomic<bool> &isCancelled,
                                       const NativeSoundConsumer &consumeNative, bool retainSource,
                                       const audio::DecodedAssetCache::ArchiveBatch *batch) {
  audio::AudioPreparationScope preparation(isCancelled, currentSampleRate.load());
  std::shared_ptr<audio::DecodedAssetCache> cache;
  {
    std::lock_guard lock(soundDataListMutex);
    cache = decodedAssetCache;
    if (soundDataIndexMap.contains(path) && !consumeNative) return true;
  }
  std::shared_ptr<const audio::DecodedAssetCache::DecodedSound> sound;
  if (cache) {
    sound = batch
        ? cache->LoadArchiveBytes(*batch, std::filesystem::path(path), bytes, isCancelled, {},
                                  nullptr, nullptr, bool(consumeNative))
        : cache->LoadBytes(std::filesystem::path(path), bytes, isCancelled, {},
                           nullptr, nullptr, bool(consumeNative));
  } else {
    auto decoded = std::make_shared<audio::DecodedAssetCache::DecodedSound>();
    std::vector<short> pcm;
    if (!decodeAudioBytesToPCM(path, bytes, pcm, decoded->info, isCancelled)) return false;
    decoded->pcm = std::move(pcm);
    sound = std::move(decoded);
  }
  // No decoder references encoded bytes after Load returns. Release them
  // before slicing/resampling, including cache hits and failed decodes.
  std::vector<unsigned char>().swap(bytes);
  if (!sound || !preparation.reserve(sound->pcm.size(), sound->info.channels,
                                      sound->info.samplerate)) return false;
  const bool loaded = (!consumeNative || consumeNative(sound)) &&
      (!retainSource || loadPreparedSound(path, *sound, isCancelled));
  if (cache) cache->ReleaseNativePcm(std::filesystem::path(path), sound);
  return loaded;
}

bool AudioWrapper::loadGeneratedSound(const path_t &path,
                                      std::vector<short> pcmData, int channels,
                                      int sampleRate) {
  {
    std::lock_guard<std::mutex> lock(soundDataListMutex);
    if (soundDataIndexMap.contains(path)) {
      return true;
    }
  }

  std::atomic_bool isCancelled = false;
  return loadDecodedSound(path, std::move(pcmData), channels, sampleRate,
                          isCancelled);
}

bool AudioWrapper::loadDecodedSound(const path_t &path,
                                    audio::SharedPcmBuffer pcmData, int channels,
                                    int sampleRate,
                                    std::atomic<bool> &isCancelled,
                                    const audio::DecodedAssetCache::DecodedSound *prepared, bool monophonic) {
  if (isCancelled) {
    return false;
  }
  if (channels <= 0 || sampleRate <= 0 ||
      pcmData.size() % static_cast<size_t>(channels) != 0) {
    SDL_Log("Invalid decoded PCM format for %s", path_t_to_utf8(path).c_str());
    return false;
  }

  audio::AudioPreparationScope preparation(isCancelled, currentSampleRate.load());
  if (!preparation.reserve(pcmData.size(), channels, sampleRate)) return false;
  auto soundData = std::make_shared<SoundData>();

  soundData->currentFrame = 0;
  soundData->monophonic = monophonic;
  soundData->channels = channels;
  soundData->sourceSampleRate = sampleRate;
  soundData->playing = false;
  soundData->sourceData = std::move(pcmData);
  soundData->sourceIsOriginal = !prepared || prepared->originalPcm;
  if (prepared) {
    soundData->durationFrameCount = prepared->durationFrames;
    soundData->durationSampleRate = prepared->durationSampleRate;
  }
  soundData->sourceFrameCount =
      soundData->sourceData.size() / static_cast<size_t>(channels);

  std::unique_lock<std::mutex> lock(soundDataListMutex);
  if (isCancelled) {
    return false;
  }
  if (soundDataIndexMap.contains(path)) {
    return true;
  }
  const std::uint64_t loadGeneration = soundLoadGeneration;
  for (;;) {
    const int targetSampleRate =
        currentSampleRate.load(std::memory_order_acquire);
    lock.unlock();
    SDL_LogVerbose(SDL_LOG_CATEGORY_APPLICATION,
                   "Target sample rate: %d, File sample rate: %d",
                   targetSampleRate, sampleRate);

    soundData->outputData = sampleRate == targetSampleRate ? soundData->sourceData :
        prepared ? prepared->FindPreparedOutput(targetSampleRate) : audio::SharedPcmBuffer{};
    if (soundData->outputData.empty() && !soundData->sourceData.empty()) {
      soundData->outputData = audio::ResamplePcm(soundData->sourceData, channels,
                                                 sampleRate, targetSampleRate, &isCancelled,
                                                 soundData->durationFrameCount, soundData->durationSampleRate);
    }
    if ((!soundData->sourceData.empty() && soundData->outputData.empty()) ||
        isCancelled) {
      return false;
    }
    if (prepared) prepared->RememberPreparedOutput(targetSampleRate, soundData->outputData);
    soundData->outputFrameCount =
        soundData->outputData.size() / static_cast<size_t>(channels);

    lock.lock();
    if (isCancelled || soundLoadGeneration != loadGeneration) {
      return false;
    }
    if (soundDataIndexMap.contains(path)) {
      return true;
    }
    if (currentSampleRate.load(std::memory_order_acquire) != targetSampleRate) {
      continue;
    }
    soundData->retainOutputPcm(targetSampleRate);
    soundDataIndexMap[path] = soundDataList.size();
    soundDataList.push_back(soundData);
    return true;
  }
}

void AudioWrapper::preloadSounds(const std::vector<path_t> &paths,
                                 std::atomic<bool> &isCancelled) {
  for (const auto &path : paths) {
    loadSound(path, isCancelled);
  }
}

void AudioWrapper::clearCallbackState() {
  audio::playback::DrainRealtimeCommands(callbackState);
  audio::playback::DrainCommands(callbackState);
  audio::playback::ClearCallbackSounds(callbackState);
  callbackState.commandReadCursor.store(0, std::memory_order_release);
  callbackState.commandWriteCursor.store(0, std::memory_order_release);
  callbackState.ordinaryCommandCount.store(0, std::memory_order_release);
  callbackState.ownerControlCommandCount.store(0,
                                               std::memory_order_release);
  callbackState.ownerRetirementCommandCount.store(0,
                                                  std::memory_order_release);
  callbackState.realtimeCommandReadCursor.store(0, std::memory_order_release);
  callbackState.realtimeCommandWriteCursor.store(0,
                                                 std::memory_order_release);
}

bool AudioWrapper::playSound(const path_t &path, audio::Bus bus,
                             long long startOffsetMicros) {
  return playSound(path, bus, startOffsetMicros, 1.0F);
}

bool AudioWrapper::playSound(const path_t &path, audio::Bus bus,
                             long long startOffsetMicros, float gain, std::uint64_t voiceId,
                             std::optional<audio::VoiceRestorePosition> restore) {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);

  const auto indexIt = soundDataIndexMap.find(path);
  if (indexIt == soundDataIndexMap.end()) {
    SDL_Log("Sound not found: %s", path_t_to_utf8(path).c_str());
    return false;
  }

  auto &soundData = soundDataList[indexIt->second];
  const auto started = startDeviceWithLifecycleAndSoundLocked();
  if (!started.success) {
    SDL_LogError(SDL_LOG_CATEGORY_AUDIO, "Audio start failed for %s: %s",
                 path_t_to_utf8(path).c_str(), started.diagnostic.c_str());
    return false;
  }
  const int sampleRate = currentSampleRate.load(std::memory_order_acquire);
  const int speed = playbackRatePercent.load(std::memory_order_acquire);
  std::uint64_t position = 0;
  if (restore) {
    position = audio::frame_timing::restoredPosition(
        restore->triggerMicros, restore->originMicros, sampleRate, speed);
  } else {
    const auto frames = std::min<std::uint64_t>(soundData->outputFrameCount,
        static_cast<std::uint64_t>(std::max(0LL, startOffsetMicros)) / 1000000 * sampleRate +
        static_cast<std::uint64_t>(std::max(0LL, startOffsetMicros)) % 1000000 * sampleRate / 1000000);
    position = audio::frame_timing::positionAfter(frames, 100);
  }
  const auto startFrame = static_cast<std::size_t>(position >> 32);
  const auto startFractionQ32 = static_cast<std::uint32_t>(position);
  if (startFrame >= soundData->outputFrameCount) {
    return false;
  }

  {
    std::lock_guard<std::mutex> commandLock(audioCommandMutex);
    if (!audio::playback::EnqueueCommand(callbackState,
                                         {.type = AudioCommandType::PlayNow,
                                          .soundData = soundData.get(),
                                          .bus = bus,
                                          .startFrame = startFrame,
                                          .startFractionQ32 = startFractionQ32,
                                          .gain = gain,
                                          .voiceId = voiceId})) {
      SDL_Log("Audio command queue full; dropping %s",
              path_t_to_utf8(path).c_str());
      return false;
    }
  }
  return true;
}

bool AudioWrapper::setKeysoundVoiceGain(std::uint64_t voiceId, float gain) {
  std::lock_guard<std::mutex> commandLock(audioCommandMutex);
  return audio::playback::EnqueueCommand(callbackState,
      {.type = AudioCommandType::SetVoiceGain, .bus = audio::Bus::Keysound,
       .gain = gain, .voiceId = voiceId});
}

void AudioWrapper::cleanupRetiredSkinSoundsLocked() noexcept {
  for (auto found = retiredSkinSounds.begin();
       found != retiredSkinSounds.end();) {
    if (found->soundData != nullptr && found->retirementSequence != 0 &&
        found->soundData->ownerControlAcknowledgedSequence.load(
            std::memory_order_acquire) >= found->retirementSequence) {
      skinSoundDecodedBytes -= found->decodedBytes;
      found = retiredSkinSounds.erase(found);
    } else {
      ++found;
    }
  }
}

void AudioWrapper::refreshSkinSoundDecodedBytesLocked() noexcept {
  skinSoundDecodedBytes = 0;
  const auto account = [&](auto &record) {
    record.decodedBytes = record.soundData ? record.soundData->outputData.size() * sizeof(short) : 0;
    skinSoundDecodedBytes += record.decodedBytes;
  };
  for (auto &[identity, record] : skinSounds) account(record);
  for (auto &record : retiredSkinSounds) account(record);
}

audio::SkinSoundLoadResult AudioWrapper::loadSkinSound(
    const path_t &path, std::atomic<bool> &isCancelled,
    std::size_t maximumEncodedBytes,
    std::size_t maximumTotalDecodedBytes, std::stop_token stop) noexcept {
  try {
    if (isCancelled || maximumTotalDecodedBytes == 0) {
      return {};
    }

    audio::AudioPreparationScope preparation(isCancelled, currentSampleRate.load(), stop);
    std::shared_ptr<SoundData> privateSound;
    std::size_t remainingDecodedSamples = 0;
    int preparedSampleRate = 0;
    std::uint64_t loadGeneration = 0;
    {
      std::lock_guard<std::mutex> lock(soundDataListMutex);
      cleanupRetiredSkinSoundsLocked();
      loadGeneration = soundLoadGeneration;
      if (skinSoundDecodedBytes > maximumTotalDecodedBytes) {
        return {};
      }
      remainingDecodedSamples =
          (maximumTotalDecodedBytes - skinSoundDecodedBytes) / sizeof(short);
      if (remainingDecodedSamples == 0) return {};
      if (skinSounds.size() + retiredSkinSounds.size() >=
          kOwnerControlCommandQueueSize) {
        return {};
      }
      if (const auto shared = soundDataIndexMap.find(path);
          shared != soundDataIndexMap.end()) {
        const auto &source = soundDataList[shared->second];
        if (source == nullptr) return {};
        const std::size_t samples = source->outputData.size();
        if (samples > std::numeric_limits<std::size_t>::max() / sizeof(short)) {
          return {};
        }
        const std::size_t decodedBytes = samples * sizeof(short);
        if (decodedBytes > maximumTotalDecodedBytes ||
            skinSoundDecodedBytes >
                maximumTotalDecodedBytes - decodedBytes) {
          return {};
        }
        privateSound = std::make_shared<SoundData>();
        privateSound->channels = source->channels;
        privateSound->sourceSampleRate = source->sourceSampleRate;
        privateSound->sourceIsOriginal = source->sourceIsOriginal;
        privateSound->durationFrameCount = source->durationFrameCount;
        privateSound->durationSampleRate = source->durationSampleRate;
        privateSound->sourceData = source->sourceData;
        privateSound->outputData = source->outputData;
        privateSound->sourceFrameCount = source->sourceFrameCount;
        privateSound->outputFrameCount = source->outputFrameCount;
        preparedSampleRate = currentSampleRate.load(std::memory_order_acquire);
      }
    }

    if (privateSound == nullptr) {
      std::vector<short> pcmData;
      SF_INFO sfInfo{};
      if (!decodeSkinSoundBundleAware(
              path, pcmData, sfInfo, isCancelled,
              {.maximumEncodedBytes = maximumEncodedBytes,
               .maximumPcmSamples = audio::DecodedAssetCache::kMaximumPcmAssetBytes / sizeof(short),
               .maximumOutputSamples = remainingDecodedSamples,
               .outputSampleRate = currentSampleRate.load(std::memory_order_acquire)},
              stop) ||
          isCancelled || sfInfo.channels <= 0 || sfInfo.samplerate <= 0 ||
          pcmData.size() % static_cast<std::size_t>(sfInfo.channels) != 0) {
        return {};
      }
      privateSound = std::make_shared<SoundData>();
      privateSound->channels = sfInfo.channels;
      privateSound->sourceSampleRate = sfInfo.samplerate;
      privateSound->sourceData = std::move(pcmData);
      privateSound->sourceFrameCount =
          privateSound->sourceData.size() /
          static_cast<std::size_t>(privateSound->channels);
      const int targetSampleRate =
          currentSampleRate.load(std::memory_order_acquire);
      preparedSampleRate = targetSampleRate;
      const auto outputSamples = audio::ProjectedResampledPcmSampleCount(
          privateSound->sourceData.size(), privateSound->channels,
          privateSound->sourceSampleRate, targetSampleRate);
      if (!outputSamples || *outputSamples > remainingDecodedSamples) {
        return {};
      }
      if (!preparation.reserve(privateSound->sourceData.size(), privateSound->channels,
                               privateSound->sourceSampleRate)) return {};
      privateSound->outputData = privateSound->sourceSampleRate == targetSampleRate
          ? privateSound->sourceData : audio::SharedPcmBuffer(audio::ResamplePcm(
          privateSound->sourceData, privateSound->channels,
          privateSound->sourceSampleRate, targetSampleRate, &isCancelled,
          privateSound->durationFrameCount, privateSound->durationSampleRate));
      if ((!privateSound->sourceData.empty() &&
           privateSound->outputData.empty()) ||
          isCancelled) {
        return {};
      }
      privateSound->outputFrameCount =
          privateSound->outputData.size() /
          static_cast<std::size_t>(privateSound->channels);
    }

    for (;;) {
      // Decode/conversion can overlap device configuration. Publish only PCM
      // prepared for the rate that is still current under the owner lock.
      const int targetSampleRate = currentSampleRate.load(std::memory_order_acquire);
      if (preparedSampleRate != targetSampleRate) {
        const auto outputSamples = audio::ProjectedResampledPcmSampleCount(
            privateSound->sourceData.size(), privateSound->channels,
            privateSound->sourceSampleRate, targetSampleRate);
        if (!outputSamples || *outputSamples > remainingDecodedSamples) return {};
        if (!preparation.reserve(privateSound->sourceData.size(), privateSound->channels,
                                 privateSound->sourceSampleRate)) return {};
        privateSound->outputData = privateSound->sourceSampleRate == targetSampleRate
            ? privateSound->sourceData : audio::SharedPcmBuffer(audio::ResamplePcm(
            privateSound->sourceData, privateSound->channels,
            privateSound->sourceSampleRate, targetSampleRate, &isCancelled,
            privateSound->durationFrameCount, privateSound->durationSampleRate));
        if ((!privateSound->sourceData.empty() && privateSound->outputData.empty()) ||
            isCancelled || stop.stop_requested()) return {};
        privateSound->outputFrameCount =
            privateSound->outputData.size() / static_cast<std::size_t>(privateSound->channels);
        preparedSampleRate = targetSampleRate;
      }
      // Publication discards the native buffer and aliases both handles to output.
      const std::size_t sampleCount = privateSound->outputData.size();
      if (sampleCount >
          std::numeric_limits<std::size_t>::max() / sizeof(short)) {
        return {};
      }
      const std::size_t decodedBytes = sampleCount * sizeof(short);

      std::lock_guard<std::mutex> lock(soundDataListMutex);
      cleanupRetiredSkinSoundsLocked();
      if (isCancelled || stop.stop_requested() || soundLoadGeneration != loadGeneration ||
          decodedBytes > maximumTotalDecodedBytes ||
          skinSoundDecodedBytes > maximumTotalDecodedBytes - decodedBytes ||
          skinSounds.size() + retiredSkinSounds.size() >=
              kOwnerControlCommandQueueSize) {
        return {};
      }
      if (currentSampleRate.load(std::memory_order_acquire) != preparedSampleRate)
        continue;
      privateSound->retainOutputPcm(preparedSampleRate);
      audio::SkinSoundHandle handle{.value = ++nextSkinSoundHandle};
      if (!handle) {
        handle.value = ++nextSkinSoundHandle;
      }
      auto [unused, inserted] = skinSounds.emplace(
          handle.value,
          SkinSoundRecord{.soundData = std::move(privateSound),
                          .decodedBytes = decodedBytes});
      (void)unused;
      if (!inserted) {
        return {};
      }
      skinSoundDecodedBytes += decodedBytes;
      return {.handle = handle, .decodedBytes = decodedBytes};
    }
  } catch (...) {
    return {};
  }
}

bool AudioWrapper::playSkinSound(audio::SkinSoundHandle handle, float gain,
                                 bool loop, audio::Bus bus) noexcept {
  try {
    std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
    std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);
    cleanupRetiredSkinSoundsLocked();
    const auto found = skinSounds.find(handle.value);
    if (found == skinSounds.end() || found->second.soundData == nullptr) {
      return false;
    }
    const auto started = startDeviceWithLifecycleAndSoundLocked();
    if (!started.success) {
      return false;
    }
    std::lock_guard<std::mutex> commandLock(audioCommandMutex);
    std::uint64_t submissionSequence = 0;
    const bool accepted = audio::playback::EnqueueCommand(
        callbackState,
        {.type = AudioCommandType::PlayNow,
         .soundData = found->second.soundData.get(),
         .bus = bus,
         .gain = gain,
         .loop = loop},
        &submissionSequence);
    if (accepted) {
      found->second.lastPlaySequence = submissionSequence;
    }
    return accepted;
  } catch (...) {
    return false;
  }
}

bool AudioWrapper::stopSkinSound(audio::SkinSoundHandle handle) noexcept {
  try {
    std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
    std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);
    cleanupRetiredSkinSoundsLocked();
    const auto found = skinSounds.find(handle.value);
    if (found == skinSounds.end() || found->second.soundData == nullptr) {
      return true;
    }
    const auto observed =
        backend != nullptr
            ? backend->observeState()
            : audio::playback::BackendStateObservation{
                  .state = audio::playback::BackendRunState::Stopped};
    backendState.store(observed.state, std::memory_order_release);
    std::lock_guard<std::mutex> commandLock(audioCommandMutex);
    if (audio::playback::CanMutateCallbackStateDirectly(observed.state)) {
      audio::playback::DrainCommands(callbackState);
      audio::playback::RemoveSound(callbackState,
                                   found->second.soundData.get());
      found->second.lastPlaySequence = 0;
      found->second.pendingStopSequence = 0;
      return true;
    }
    if (found->second.pendingStopSequence >
        found->second.lastPlaySequence) {
      return true;
    }
    std::uint64_t submissionSequence = 0;
    if (!audio::playback::EnqueueOwnerControlCommand(
            callbackState, {.type = AudioCommandType::StopOwner,
                            .soundData = found->second.soundData.get()},
            &submissionSequence)) {
      return false;
    }
    found->second.pendingStopSequence = submissionSequence;
    return true;
  } catch (...) {
    return false;
  }
}

bool AudioWrapper::disposeSkinSound(audio::SkinSoundHandle handle) noexcept {
  return retireSkinSound(handle);
}

bool AudioWrapper::retireSkinSoundForTeardown(
    audio::SkinSoundHandle handle) noexcept {
  return retireSkinSound(handle);
}

bool AudioWrapper::retireSkinSound(audio::SkinSoundHandle handle) noexcept {
  try {
    std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
    std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);
    cleanupRetiredSkinSoundsLocked();
    const auto found = skinSounds.find(handle.value);
    if (found == skinSounds.end() || found->second.soundData == nullptr) {
      return true;
    }
    const auto observed =
        backend != nullptr
            ? backend->observeState()
            : audio::playback::BackendStateObservation{
                  .state = audio::playback::BackendRunState::Stopped};
    backendState.store(observed.state, std::memory_order_release);
    if (audio::playback::CanMutateCallbackStateDirectly(observed.state)) {
      std::lock_guard<std::mutex> commandLock(audioCommandMutex);
      audio::playback::DrainCommands(callbackState);
      audio::playback::RemoveSound(callbackState,
                                   found->second.soundData.get());
      skinSoundDecodedBytes -= found->second.decodedBytes;
      skinSounds.erase(found);
      return true;
    }
    if (found->second.pendingStopSequence >
        found->second.lastPlaySequence) {
      found->second.retirementSequence = found->second.pendingStopSequence;
      if (found->second.soundData->ownerControlAcknowledgedSequence.load(
              std::memory_order_acquire) >=
          found->second.retirementSequence) {
        skinSoundDecodedBytes -= found->second.decodedBytes;
        skinSounds.erase(found);
        return true;
      }
    } else {
      std::lock_guard<std::mutex> commandLock(audioCommandMutex);
      std::uint64_t submissionSequence = 0;
      if (!audio::playback::EnqueueOwnerRetirementCommand(
              callbackState, {.type = AudioCommandType::StopOwner,
                              .soundData = found->second.soundData.get()},
              &submissionSequence)) {
        return false;
      }
      found->second.pendingStopSequence = submissionSequence;
      found->second.retirementSequence = submissionSequence;
    }
    if (found->second.retirementSequence == 0) {
      return false;
    }
    retiredSkinSounds.push_back(std::move(found->second));
    skinSounds.erase(found);
    return true;
  } catch (...) {
    return false;
  }
}

bool AudioWrapper::playSkinSound(const path_t &path, float gain, bool loop) {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);

  const auto indexIt = soundDataIndexMap.find(path);
  if (indexIt == soundDataIndexMap.end()) {
    SDL_Log("Skin sound not found: %s", path_t_to_utf8(path).c_str());
    return false;
  }
  const auto started = startDeviceWithLifecycleAndSoundLocked();
  if (!started.success) {
    SDL_LogError(SDL_LOG_CATEGORY_AUDIO, "Skin audio start failed for %s: %s",
                 path_t_to_utf8(path).c_str(), started.diagnostic.c_str());
    return false;
  }
  std::lock_guard<std::mutex> commandLock(audioCommandMutex);
  return audio::playback::EnqueueCommand(
      callbackState,
      {.type = AudioCommandType::PlayNow,
       .soundData = soundDataList[indexIt->second].get(),
       .bus = audio::Bus::System,
       .gain = gain,
       .loop = loop});
}

audio::playback::BackendOperationResult
AudioWrapper::stopSkinSound(const path_t &path) {
  return mutateSkinSound(path, false);
}

audio::playback::BackendOperationResult
AudioWrapper::disposeSkinSound(const path_t &path) {
  return mutateSkinSound(path, true);
}

audio::playback::BackendOperationResult
AudioWrapper::mutateSkinSound(const path_t &path, bool dispose) {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);
  const auto indexIt = soundDataIndexMap.find(path);
  if (indexIt == soundDataIndexMap.end()) {
    return {.success = true};
  }
  if (!backend) {
    closeRealtimeSoundGateAndWait();
    backendState.store(audio::playback::BackendRunState::Unknown,
                       std::memory_order_release);
    return {.success = false, .diagnostic = "Audio backend is unavailable"};
  }

  closeRealtimeSoundGateAndWait();
  const auto observed = backend->observeState();
  backendState.store(observed.state, std::memory_order_release);
  if (observed.state == audio::playback::BackendRunState::Unknown) {
    return {.success = false,
            .diagnostic = observed.diagnostic.empty()
                              ? "Audio backend state is unavailable"
                              : observed.diagnostic};
  }
  const bool restart =
      observed.state == audio::playback::BackendRunState::Running;
  if (restart) {
    const auto stopped = backend->stopAndDrain();
    if (!stopped.success) {
      openRealtimeSoundGate();
      return stopped;
    }
    backendState.store(audio::playback::BackendRunState::Stopped,
                       std::memory_order_release);
  }

  SoundData *target = soundDataList[indexIt->second].get();
  {
    std::lock_guard<std::mutex> commandLock(audioCommandMutex);
    audio::playback::DrainRealtimeCommands(callbackState);
    audio::playback::DrainCommands(callbackState);
    audio::playback::RemoveSound(callbackState, target);
  }

  if (dispose) {
    const std::size_t removedIndex = indexIt->second;
    soundDataList.erase(soundDataList.begin() + removedIndex);
    soundDataIndexMap.erase(indexIt);
    for (auto &[retainedPath, retainedIndex] : soundDataIndexMap) {
      (void)retainedPath;
      if (retainedIndex > removedIndex) {
        --retainedIndex;
      }
    }
  }

  if (!restart) {
    return {.success = true};
  }
  const auto started = startDeviceWithLifecycleAndSoundLocked();
  if (!started.success) {
    return started;
  }
  return {.success = true};
}

std::optional<long long>
AudioWrapper::getSoundDurationMicros(const path_t &path) const {
  std::lock_guard<std::mutex> lock(soundDataListMutex);

  const auto indexIt = soundDataIndexMap.find(path);
  if (indexIt == soundDataIndexMap.end()) {
    return std::nullopt;
  }

  const auto &soundData = soundDataList[indexIt->second];
  const int sampleRate = currentSampleRate.load(std::memory_order_acquire);
  if (soundData == nullptr || sampleRate <= 0) {
    return std::nullopt;
  }
  return static_cast<long long>(
      static_cast<double>(soundData->outputFrameCount) * 1000000.0 /
      static_cast<double>(sampleRate));
}

bool AudioWrapper::canRestoreSound(const path_t &path, audio::VoiceRestorePosition restore) const {
  std::lock_guard<std::mutex> lock(soundDataListMutex);
  const auto found = soundDataIndexMap.find(path);
  if (found == soundDataIndexMap.end()) return false;
  const auto &sound = soundDataList[found->second];
  if (!sound) return false;
  const auto position = audio::frame_timing::restoredPosition(
      restore.triggerMicros, restore.originMicros,
      currentSampleRate.load(std::memory_order_acquire),
      playbackRatePercent.load(std::memory_order_acquire));
  return (position >> 32) < sound->outputFrameCount;
}

bool AudioWrapper::scheduleSound(const path_t &path, audio::Bus bus,
                                 long long startMicros) {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);

  const auto indexIt = soundDataIndexMap.find(path);
  if (indexIt == soundDataIndexMap.end()) {
    SDL_Log("Sound not found: %s", path_t_to_utf8(path).c_str());
    return false;
  }

  auto &soundData = soundDataList[indexIt->second];
  const auto started = startDeviceWithLifecycleAndSoundLocked();
  if (!started.success) {
    SDL_LogError(SDL_LOG_CATEGORY_AUDIO,
                 "Audio start failed for scheduled %s: %s",
                 path_t_to_utf8(path).c_str(), started.diagnostic.c_str());
    return false;
  }
  const uint64_t sequence =
      scheduledSoundSequence.fetch_add(1, std::memory_order_acq_rel);

  {
    std::lock_guard<std::mutex> commandLock(audioCommandMutex);
    if (!audio::playback::EnqueueCommand(callbackState,
                                         {.type = AudioCommandType::Schedule,
                                          .soundData = soundData.get(),
                                          .bus = bus,
                                          .startMicros = startMicros,
                                          .sequence = sequence})) {
      SDL_Log("Audio command queue full; dropping scheduled %s",
              path_t_to_utf8(path).c_str());
      return false;
    }
  }

  return true;
}

std::optional<audio::RealtimeSoundHandle>
AudioWrapper::resolveRealtimeSound(const path_t &path) const {
  std::lock_guard<std::mutex> lock(soundDataListMutex);
  const auto indexIt = soundDataIndexMap.find(path);
  if (indexIt == soundDataIndexMap.end() ||
      indexIt->second >= soundDataList.size() ||
      soundDataList[indexIt->second] == nullptr) {
    return std::nullopt;
  }
  return audio::RealtimeSoundHandle(soundDataList[indexIt->second]);
}

std::optional<RealtimeAudioCommandReservation>
AudioWrapper::tryReserveRealtimeSoundCommand() const noexcept {
  if (!realtimeSoundGateOpen.load(std::memory_order_acquire)) {
    return std::nullopt;
  }
  realtimeSoundReservations.fetch_add(1, std::memory_order_acq_rel);
  if (!realtimeSoundGateOpen.load(std::memory_order_acquire) ||
      backendState.load(std::memory_order_acquire) !=
          audio::playback::BackendRunState::Running) {
    releaseRealtimeSoundReservation();
    return std::nullopt;
  }
  auto reservation =
      audio::playback::TryReserveRealtimeCommand(callbackState);
  if (!reservation.has_value()) {
    releaseRealtimeSoundReservation();
  }
  return reservation;
}

bool AudioWrapper::commitRealtimeKeysound(
    RealtimeAudioCommandReservation reservation,
    const audio::RealtimeSoundHandle &handle, size_t startFrame,
    std::uint64_t voiceId) noexcept {
  const bool committed =
      backendState.load(std::memory_order_acquire) ==
          audio::playback::BackendRunState::Running &&
      handle.valid() &&
      audio::playback::CommitRealtimeCommand(
          callbackState, reservation,
          {.type = AudioCommandType::PlayNow,
           .soundData = handle.soundData_.get(),
           .bus = audio::Bus::Keysound,
           .startFrame = startFrame,
           .voiceId = voiceId});
  releaseRealtimeSoundReservation();
  return committed;
}

bool AudioWrapper::commitRealtimeVoiceGain(
    RealtimeAudioCommandReservation reservation, std::uint64_t voiceId,
    float gain) noexcept {
  const bool committed = backendState.load(std::memory_order_acquire) ==
      audio::playback::BackendRunState::Running &&
      audio::playback::CommitRealtimeCommand(callbackState, reservation,
          {.type = AudioCommandType::SetVoiceGain, .bus = audio::Bus::Keysound,
           .gain = gain, .voiceId = voiceId});
  releaseRealtimeSoundReservation();
  return committed;
}

void AudioWrapper::cancelRealtimeSoundCommand(
    RealtimeAudioCommandReservation reservation) noexcept {
  (void)reservation;
  releaseRealtimeSoundReservation();
}

void AudioWrapper::openRealtimeSoundGate() noexcept {
  realtimeSoundGateOpen.store(true, std::memory_order_release);
}

void AudioWrapper::closeRealtimeSoundGateAndWait() noexcept {
  realtimeSoundGateOpen.store(false, std::memory_order_release);
  std::uint32_t reservations =
      realtimeSoundReservations.load(std::memory_order_acquire);
  while (reservations != 0) {
    realtimeSoundReservations.wait(reservations, std::memory_order_acquire);
    reservations =
        realtimeSoundReservations.load(std::memory_order_acquire);
  }
}

void AudioWrapper::releaseRealtimeSoundReservation() const noexcept {
  if (realtimeSoundReservations.fetch_sub(1, std::memory_order_acq_rel) == 1) {
    realtimeSoundReservations.notify_all();
  }
}

bool AudioWrapper::stageScheduledSound(const path_t &path, audio::Bus bus,
                                       long long startMicros, std::uint64_t voiceId,
                                       bool setVoiceGain, float gain) {
  const ScheduledAudioEvent event{.timeMicros = startMicros, .wav = 0, .bus = bus,
                                  .voiceId = voiceId, .setVoiceGain = setVoiceGain,
                                  .gain = gain};
  return stageScheduledSoundsImpl({&event, 1}, [&](int) { return &path; });
}

bool AudioWrapper::stageScheduledSounds(
    std::span<const ScheduledAudioEvent> events,
    const std::unordered_map<int, path_t> &paths) {
  return stageScheduledSoundsImpl(events, [&](int wav) -> const path_t * {
    const auto found = paths.find(wav);
    return found == paths.end() ? nullptr : &found->second;
  });
}

template <typename FindPath>
bool AudioWrapper::stageScheduledSoundsImpl(
    std::span<const ScheduledAudioEvent> events, FindPath findPath) {
  if (events.empty()) return true;
  std::lock_guard lifecycleLock(deviceLifecycleMutex);
  std::lock_guard soundDataLock(soundDataListMutex);

  // Validate under the same locks used to publish. A missing owner or failed
  // growth must leave the previous schedule intact, including on a seek.
  size_t count = 0;
  for (const auto &event : events) {
    const auto *path = findPath(event.wav);
    if (!path) continue;
    const auto owner = soundDataIndexMap.find(*path);
    if (owner == soundDataIndexMap.end() ||
        owner->second >= soundDataList.size() || !soundDataList[owner->second]) {
      SDL_Log("Sound not found: %s", path_t_to_utf8(*path).c_str());
      return false;
    }
    ++count;
  }
  if (count == 0) return true;

  if (!backend) {
    closeRealtimeSoundGateAndWait();
    backendState.store(audio::playback::BackendRunState::Unknown,
                       std::memory_order_release);
    SDL_LogError(SDL_LOG_CATEGORY_AUDIO,
                 "Audio backend is unavailable for chart scheduling");
    return false;
  }
  const auto observed = backend->observeState();
  backendState.store(observed.state, std::memory_order_release);
  if (!audio::playback::CanMutateCallbackStateDirectly(observed.state)) {
    SDL_LogError(SDL_LOG_CATEGORY_AUDIO,
                 "Audio backend is not stopped for chart scheduling: %s",
                 observed.diagnostic.c_str());
    return false;
  }
  closeRealtimeSoundGateAndWait();

  std::lock_guard commandLock(audioCommandMutex);
  if (count > std::numeric_limits<size_t>::max() - callbackState.scheduledSoundCount ||
      !audio::playback::PrepareScheduledSoundCapacity(
          callbackState, callbackState.scheduledSoundCount + count)) {
    SDL_LogError(SDL_LOG_CATEGORY_AUDIO,
                 "Unable to allocate the complete chart audio schedule");
    return false;
  }
  auto sequence = scheduledSoundSequence.fetch_add(count, std::memory_order_acq_rel);
  for (const auto &event : events) {
    const auto *path = findPath(event.wav);
    if (!path) continue;
    const auto &sound = soundDataList[soundDataIndexMap.at(*path)];
    if (!audio::playback::InsertScheduledSound(
            callbackState, {.soundData = sound.get(),
                            .bus = event.bus,
                            .startMicros = event.timeMicros,
                            .sequence = sequence++,
                            .gain = event.gain,
                            .voiceId = event.voiceId,
                            .setVoiceGain = event.setVoiceGain})) {
      return false;
    }
  }
  return true;
}

audio::playback::BackendOperationResult AudioWrapper::startDevice() {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);
  return startDeviceWithLifecycleAndSoundLocked();
}

audio::playback::BackendOperationResult
AudioWrapper::startDeviceWithLifecycleAndSoundLocked() {
  if (!backend) {
    closeRealtimeSoundGateAndWait();
    backendState.store(audio::playback::BackendRunState::Unknown,
                       std::memory_order_release);
    return {.success = false, .diagnostic = "Audio backend is unavailable"};
  }

  int targetSampleRate = backend->outputSampleRate();
  if (targetSampleRate <= 0) {
    targetSampleRate = 44100;
  }
  const auto observed = backend->observeState();
  backendState.store(observed.state, std::memory_order_release);
  if (observed.state == audio::playback::BackendRunState::Running &&
      currentSampleRate.load(std::memory_order_acquire) == targetSampleRate) {
    // A software node can remain enabled while the native device has stopped
    // externally. Its idempotent start also recovers that shared output.
    if (backendFactory && backendFactory->renderFormat() != audio::RenderFormat::Signed16) {
      const auto started = backend->start();
      if (!started.success) {
        closeRealtimeSoundGateAndWait();
        return started;
      }
    }
    openRealtimeSoundGate();
    return {.success = true};
  }

  closeRealtimeSoundGateAndWait();
  std::lock_guard<std::mutex> commandLock(audioCommandMutex);
  if (observed.state == audio::playback::BackendRunState::Stopped) {
    invalidateNativePresentationHistory();
  }
  std::vector<SoundData *> sounds;
  sounds.reserve(soundDataList.size());
  for (const auto &soundData : soundDataList) {
    if (soundData != nullptr) {
      sounds.push_back(soundData.get());
    }
  }
  for (const auto &[identity, record] : skinSounds) {
    (void)identity;
    if (record.soundData != nullptr) {
      sounds.push_back(record.soundData.get());
    }
  }
  for (const auto &record : retiredSkinSounds) {
    if (record.soundData != nullptr) {
      sounds.push_back(record.soundData.get());
    }
  }

  auto result = audio::playback::EnsureBackendStartedAtOutputRate(
      *backend, sounds, callbackState, targetSampleRate, currentSampleRate,
      audioClockFrameCursor, backendState);
  refreshSkinSoundDecodedBytesLocked();
  if (result.success) {
    openRealtimeSoundGate();
    if (const auto *configurable =
            dynamic_cast<const ConfigurableBackendLifecycle *>(backend.get())) {
      runtimeState_ = configurable->runtimeState();
    } else {
      runtimeState_.effectiveSampleRate =
          static_cast<std::uint32_t>(std::max(0, targetSampleRate));
    }
  }
  return result;
}

audio::playback::BackendOperationResult AudioWrapper::stopSounds() {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  std::lock_guard<std::mutex> commandLock(audioCommandMutex);
  return stopSoundsWithLifecycleAndCommandLocked();
}

audio::playback::BackendOperationResult
AudioWrapper::stopSoundsWithLifecycleAndCommandLocked() {
  closeRealtimeSoundGateAndWait();
  if (!backend) {
    backendState.store(audio::playback::BackendRunState::Stopped,
                       std::memory_order_release);
    clearCallbackState();
    return {.success = true};
  }
  const auto stopped = audio::playback::StopBackendAndClearCallbackState(
      *backend, callbackState, backendState);
  if (!stopped.success) {
    SDL_LogError(SDL_LOG_CATEGORY_AUDIO, "Audio stop failed: %s",
                 stopped.diagnostic.c_str());
  }
  return stopped;
}

audio::playback::BackendOperationResult
AudioWrapper::unloadSound(const path_t &path) {
  return pruneSounds({path});
}

audio::playback::BackendOperationResult
AudioWrapper::pruneSounds(const std::vector<path_t> &paths) {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);
  std::vector<size_t> removedIndices;
  removedIndices.reserve(paths.size());
  for (const path_t &path : paths) {
    if (const auto indexIt = soundDataIndexMap.find(path);
        indexIt != soundDataIndexMap.end()) {
      removedIndices.push_back(indexIt->second);
    }
  }
  std::sort(removedIndices.begin(), removedIndices.end());
  removedIndices.erase(
      std::unique(removedIndices.begin(), removedIndices.end()),
      removedIndices.end());
  if (removedIndices.empty()) {
    return {.success = true};
  }

  bool resumeSystemSounds = false;
  {
    std::lock_guard<std::mutex> commandLock(audioCommandMutex);
    closeRealtimeSoundGateAndWait();
    const auto observed =
        backend != nullptr
            ? backend->observeState()
            : audio::playback::BackendStateObservation{
                  .state = audio::playback::BackendRunState::Stopped};
    backendState.store(observed.state, std::memory_order_release);
    if (backend != nullptr) {
      const auto stopped = audio::playback::ConfirmBackendStopped(
          *backend, observed, backendState);
      if (!stopped.success) {
        return stopped;
      }
    }
    audio::playback::DrainRealtimeCommands(callbackState);
    audio::playback::DrainCommands(callbackState);
    audio::playback::ClearCallbackSounds(callbackState, true);
    for (const size_t index : removedIndices) {
      auto &soundData = soundDataList[index];
      audio::playback::RemoveSound(callbackState, soundData.get());
      soundData->retired.store(true, std::memory_order_release);
    }
    resumeSystemSounds =
        observed.state == audio::playback::BackendRunState::Running &&
        (callbackState.playingSoundCount != 0 ||
         callbackState.scheduledSoundCount != 0);
  }

  if (resumeSystemSounds) {
    const auto started = startDeviceWithLifecycleAndSoundLocked();
    if (!started.success) {
      for (const size_t index : removedIndices) {
        soundDataList[index]->retired.store(false, std::memory_order_release);
      }
      return started;
    }
  }

  for (auto indexIt = removedIndices.rbegin(); indexIt != removedIndices.rend();
       ++indexIt) {
    soundDataList.erase(soundDataList.begin() + *indexIt);
  }
  for (auto mapIt = soundDataIndexMap.begin();
       mapIt != soundDataIndexMap.end();) {
    const size_t oldIndex = mapIt->second;
    if (std::binary_search(removedIndices.begin(), removedIndices.end(),
                           oldIndex)) {
      mapIt = soundDataIndexMap.erase(mapIt);
      continue;
    }
    mapIt->second -= static_cast<size_t>(
        std::distance(removedIndices.begin(),
                      std::lower_bound(removedIndices.begin(),
                                       removedIndices.end(), oldIndex)));
    ++mapIt;
  }
  return {.success = true};
}

audio::playback::BackendOperationResult AudioWrapper::unloadSounds(
    const std::function<audio::playback::BackendOperationResult()> &beforeDiscard) {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);
  std::lock_guard<std::mutex> commandLock(audioCommandMutex);
  const auto stopped = stopSoundsWithLifecycleAndCommandLocked();
  if (!stopped.success) {
    return stopped;
  }
  if (beforeDiscard) {
    const auto admitted = beforeDiscard();
    if (!admitted.success) return admitted;
  }
  ++soundLoadGeneration;
  soundDataList.clear();
  soundDataIndexMap.clear();
  skinSounds.clear();
  retiredSkinSounds.clear();
  skinSoundDecodedBytes = 0;
  return {.success = true};
}

audio::Capabilities AudioWrapper::capabilities() const {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  return backendFactory != nullptr ? backendFactory->capabilities()
                                   : audio::Capabilities{};
}

std::optional<bool> AudioWrapper::outputIsBluetooth(bool refresh) const {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  if (const auto *configurable = dynamic_cast<const ConfigurableBackendLifecycle *>(backend.get()))
    return configurable->outputIsBluetooth(refresh);
  return std::nullopt;
}

audio::RuntimeState AudioWrapper::runtimeState() const {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  if (const auto *configurable = dynamic_cast<const ConfigurableBackendLifecycle *>(backend.get())) {
    return configurable->runtimeState();
  }
  return runtimeState_;
}

audio::playback::BackendOperationResult
AudioWrapper::suspendRenderingWithLifecycleLocked() {
  closeRealtimeSoundGateAndWait();
  if (!backend) return {.success = true};
  return audio::playback::ConfirmBackendStopped(
      *backend, backend->observeState(), backendState);
}

bool AudioWrapper::restart(const audio::StreamRequest &request,
                           std::string &errorMessage) {
  std::lock_guard<std::mutex> lifecycleLock(deviceLifecycleMutex);
  return restartWithLifecycleLocked(request, errorMessage);
}

bool AudioWrapper::restartWithLifecycleLocked(const audio::StreamRequest &request,
                                               std::string &errorMessage) {
  errorMessage.clear();
  if (backendFactory == nullptr) {
    errorMessage = "Injected audio backend does not support reconfiguration";
    return false;
  }
  if (backend != nullptr) {
    if (backend->observeState().state !=
        audio::playback::BackendRunState::Stopped) {
      errorMessage = "Audio playback must be suspended before reconfiguration";
      return false;
    }
    closeRealtimeSoundGateAndWait();
    backend.reset();
    backendState.store(audio::playback::BackendRunState::Stopped,
                       std::memory_order_release);
  }

  auto candidate = backendFactory->open(request,
                      renderCallbackFor(backendFactory->renderFormat()),
                                        &userData, errorMessage);
  if (!candidate) {
    if (errorMessage.empty()) {
      errorMessage = "Audio backend could not open the requested stream";
    }
    return false;
  }
  candidate->setRenderTimingCallback(configurableBackendTiming, &userData);
  const audio::RuntimeState candidateState = candidate->runtimeState();
  const int targetSampleRate =
      candidateState.effectiveSampleRate == 0
          ? 44100
          : static_cast<int>(candidateState.effectiveSampleRate);

  std::lock_guard<std::mutex> soundDataLock(soundDataListMutex);
  std::lock_guard<std::mutex> commandLock(audioCommandMutex);
  invalidateNativePresentationHistory();
  std::vector<SoundData *> sounds;
  sounds.reserve(soundDataList.size());
  for (const auto &soundData : soundDataList) {
    if (soundData != nullptr) {
      sounds.push_back(soundData.get());
    }
  }
  for (const auto &[identity, record] : skinSounds) {
    (void)identity;
    if (record.soundData != nullptr) {
      sounds.push_back(record.soundData.get());
    }
  }
  for (const auto &record : retiredSkinSounds) {
    if (record.soundData != nullptr) {
      sounds.push_back(record.soundData.get());
    }
  }
  const int previousSampleRate =
      currentSampleRate.load(std::memory_order_acquire);
  std::optional<audio::playback::OutputRateTransition> transition;
  if (previousSampleRate != targetSampleRate) {
    transition = audio::playback::PrepareOutputRateTransition(
        sounds, previousSampleRate, targetSampleRate);
    if (!transition.has_value()) {
      errorMessage = "Unable to prepare PCM for requested output sample rate";
      return false;
    }
  }

  if (transition.has_value()) {
    audio::playback::CommitOutputRateTransition(std::move(*transition),
                                                callbackState);
    refreshSkinSoundDecodedBytesLocked();
    const auto previousClockFrame =
        audioClockFrameCursor.load(std::memory_order_acquire);
    if (previousClockFrame > 0) {
      const std::size_t remapped = audio::playback::RemapFramePosition(
          static_cast<std::size_t>(previousClockFrame), previousSampleRate,
          targetSampleRate);
      audioClockFrameCursor.store(
          static_cast<std::int64_t>(std::min<std::size_t>(
              remapped,
              static_cast<std::size_t>(
                  std::numeric_limits<std::int64_t>::max()))),
          std::memory_order_release);
    }
    currentSampleRate.store(targetSampleRate, std::memory_order_release);
  }

  // start() may invoke the first render callback before returning. Commit
  // callback-owned PCM, the cursor and its rate while the stream is stopped.
  // A failed start keeps this committed format so restore can resample it.
  if (!candidate->start(errorMessage)) {
    if (errorMessage.empty()) {
      errorMessage = "Audio backend could not start the requested stream";
    }
    backendState.store(audio::playback::BackendRunState::Stopped,
                       std::memory_order_release);
    return false;
  }

  runtimeState_ = candidate->runtimeState();
  backend =
      std::make_unique<ConfigurableBackendLifecycle>(std::move(candidate));
  backendState.store(audio::playback::BackendRunState::Running,
                     std::memory_order_release);
  openRealtimeSoundGate();
  return true;
}

bool AudioWrapper::restore(const audio::RuntimeState &previous,
                           std::string &errorMessage) {
  return restart(previous.request, errorMessage);
}

void AudioWrapper::setBassBoost(float db) {
  std::lock_guard<std::mutex> lock(soundDataListMutex); // Protect filter coeffs

  // Get current sample rate from backend or default
  int rate = backend ? backend->outputSampleRate() : 44100;
  if (rate == 0)
    rate = 44100;

  // Low Shelf at 100Hz
  bassFilter.setLowShelf((float)rate, 100.0f, db);
}

void AudioWrapper::setTrebleBoost(float db) {
  std::lock_guard<std::mutex> lock(soundDataListMutex); // Protect filter coeffs

  // Get current sample rate
  int rate = backend ? backend->outputSampleRate() : 44100;
  if (rate == 0)
    rate = 44100;

  // High Shelf at 3000Hz (or user preference 8-10kHz? 3kHz is mid-high, let's
  // say 4kHz)
  trebleFilter.setHighShelf((float)rate, 4000.0f, db);
}

void AudioWrapper::setReverbMix(float mix) {
  std::lock_guard<std::mutex> lock(soundDataListMutex);

  int rate = backend ? backend->outputSampleRate() : 44100;
  if (rate == 0)
    rate = 44100;

  if (!reverb.initialized) {
    reverb.init(rate);
  }
  reverb.setMix(mix);
}

void AudioWrapper::setCompressor(float threshold, float ratio) {
  std::lock_guard<std::mutex> lock(soundDataListMutex);

  int rate = backend ? backend->outputSampleRate() : 44100;
  if (rate == 0)
    rate = 44100;

  if (!compressor.enabled && ratio > 1.0f) {
    compressor.init(rate);
  }

  if (ratio <= 1.0f) {
    compressor.enabled = false;
  } else {
    compressor.setParams(threshold, ratio, 0.01f,
                         0.1f); // Default attack/release
  }
}

void AudioWrapper::setMonoAudio(bool enabled) {
  monoAudio.store(enabled, std::memory_order_release);
}

void AudioWrapper::setVolumes(const audio::Volumes &volumes) {
  bgmGain.store(audio::EffectiveGain(audio::Bus::Bgm, volumes),
                std::memory_order_release);
  keysoundGain.store(audio::EffectiveGain(audio::Bus::Keysound, volumes),
                     std::memory_order_release);
  menuSfxGain.store(audio::EffectiveGain(audio::Bus::MenuSfx, volumes),
                    std::memory_order_release);
  gameplaySfxGain.store(audio::EffectiveGain(audio::Bus::GameplaySfx, volumes),
                        std::memory_order_release);
}

void AudioWrapper::setVolumes(const player_settings::AudioSettings &settings) {
  setVolumes(audio::VolumesFromSettings(settings));
}
