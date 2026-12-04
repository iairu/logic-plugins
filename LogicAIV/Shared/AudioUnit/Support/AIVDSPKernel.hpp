//
//  AIVDSPKernel.hpp
//  AIV Vocal Chain
//
//  The render-thread side of the Audio Unit: owns the modules, moves parameter
//  values from the UI/host threads to the render thread, and runs the chain.
//
//  Signal flow
//  -----------
//    in -> Preamp (trim, polarity, colour)
//       -> Noise Gate -> Auto Level -> Pitch -> De-Esser -> EQ
//       -> FET Compressor -> Saturator -> Delay -> Reverb
//       -> True-Peak Limiter -> Output gain -> out
//
//  Threading
//  ---------
//  `setParameter` / `getParameter` may be called from any thread: they only
//  touch atomics. The render thread picks changes up at the start of a block
//  (and at each scheduled automation event) and is the only thread that ever
//  touches the modules. `initialize` allocates and must not run while
//  rendering; the host guarantees that.
//

#pragma once

#import <AudioToolbox/AudioToolbox.h>

#include <algorithm>
#include <atomic>
#include <cmath>

#import "AIVDSPClasses.hpp"
#import "AIVDSPKernelAdapter.h"

class AIVDSPKernel {
public:
  AIVDSPKernel() {
    for (auto &p : mParam)
      p.store(0.0f, std::memory_order_relaxed);
    for (auto &m : mMeter)
      m.store(0.0f, std::memory_order_relaxed);

    // Defaults. Keep in sync with AIVDemoParameters.swift.
    set(AIVParameterAddressGain, 1.0f);
    set(AIVParameterAddressInputGain, 0.0f);
    set(AIVParameterAddressSaturation, 0.0f);
    set(AIVParameterAddressPitchAmount, 50.0f);
    set(AIVParameterAddressPitchSpeed, 20.0f);
    set(AIVParameterAddressEQLowCutFreq, 80.0f);
    set(AIVParameterAddressEQBand1Freq, 120.0f);
    set(AIVParameterAddressEQBand1Q, 0.707f);
    set(AIVParameterAddressEQBand2Freq, 1000.0f);
    set(AIVParameterAddressEQBand2Q, 0.707f);
    set(AIVParameterAddressEQBand3Freq, 8000.0f);
    set(AIVParameterAddressEQBand3Q, 0.707f);
    set(AIVParameterAddressCutoff, 20000.0f);
    set(AIVParameterAddressCompThresh, 0.0f);
    set(AIVParameterAddressCompRatio, 4.0f);
    set(AIVParameterAddressCompAttack, 10.0f);
    set(AIVParameterAddressCompRelease, 100.0f);
    set(AIVParameterAddressSatDrive, 25.0f);
    set(AIVParameterAddressDelayTime, 0.25f);
    set(AIVParameterAddressDelayFeedback, 25.0f);
    set(AIVParameterAddressDelayMix, 15.0f);
    set(AIVParameterAddressReverbSize, 50.0f);
    set(AIVParameterAddressReverbDamp, 50.0f);
    set(AIVParameterAddressReverbMix, 20.0f);
    set(AIVParameterAddressAutoLevelTarget, -18.0f);
    set(AIVParameterAddressAutoLevelRange, 12.0f);
    set(AIVParameterAddressAutoLevelSpeed, 50.0f);
    set(AIVParameterAddressDeesserThresh, -30.0f);
    set(AIVParameterAddressDeesserFreq, 6000.0f);
    set(AIVParameterAddressDeesserRatio, 5.0f);
    set(AIVParameterAddressDeesserRange, -8.0f);
    set(AIVParameterAddressGateThresh, -45.0f);
    set(AIVParameterAddressGateRange, -20.0f);
    set(AIVParameterAddressGateAttack, 1.0f);
    set(AIVParameterAddressGateHold, 150.0f);
    set(AIVParameterAddressGateRelease, 300.0f);
    set(AIVParameterAddressGateHysteresis, 6.0f);
    set(AIVParameterAddressLimiterCeiling, -1.0f);
    set(AIVParameterAddressLimiterLookahead, 2.0f);
    set(AIVParameterAddressSmartEnable, 1.0f);
  }

  // MARK: - Lifecycle (not on the render thread)

  void initialize(int channelCount, double sampleRate) {
    mSampleRate = sampleRate > 1000.0 ? sampleRate : 44100.0;
    mChannelCount = std::max(1, channelCount);

    mPreamp.prepare(mSampleRate);
    mGate.prepare(mSampleRate);
    mAutoLevel.prepare(mSampleRate);
    mPitch.prepare(mSampleRate);
    mDeesser.prepare(mSampleRate);
    mEQ.prepare(mSampleRate);
    mCompressor.prepare(mSampleRate);
    mSaturator.prepare(mSampleRate);
    mDelay.prepare(mSampleRate);
    mReverb.prepare(mSampleRate);
    mLimiter.prepare(mSampleRate);

    const int maxLatency =
        kFixedLatency +
        (int)(aiv::TruePeakLimiter::kMaxLookaheadMs * 0.001 * mSampleRate) + 64;
    for (auto &d : mDryDelay)
      d.prepare(maxLatency);
    mOutputGain.prepare(20.0, mSampleRate);
    mBypassFade.prepare(10.0, mSampleRate);
    mMeterRelease = aiv::timeCoef(300.0, mSampleRate / kMeterInterval);

    // Start from the current parameter values with nothing mid-fade.
    for (int i = 0; i < kSlots; ++i)
      mLive[i] = mParam[i].load(std::memory_order_relaxed);
    pushParameters();
    snapParameters();
    mInitialized = true;
  }

  /// Clears all audio history (the host calls this on transport jumps).
  void reset() { mResetRequested.store(true, std::memory_order_release); }

  // MARK: - Parameters (any thread)

  void setParameter(AUParameterAddress address, AUValue value) {
    if (address < (AUParameterAddress)kSlots)
      mParam[address].store(value, std::memory_order_relaxed);
  }

  AUValue getParameter(AUParameterAddress address) const {
    if (address < (AUParameterAddress)kSlots)
      return mParam[address].load(std::memory_order_relaxed);
    return 0.0f;
  }

  bool isBypassed() const { return getParameter(AIVParameterAddressBypass) > 0.5f; }
  void setBypass(bool bypass) {
    setParameter(AIVParameterAddressBypass, bypass ? 1.0f : 0.0f);
  }

  AUAudioFrameCount maximumFramesToRender() const { return mMaxFramesToRender; }
  void setMaximumFramesToRender(AUAudioFrameCount maxFrames) {
    mMaxFramesToRender = maxFrames;
  }

  // MARK: - Host information (any thread)

  /// Processing delay in samples. Constant for a given look-ahead setting:
  /// switching modules on and off never changes it.
  int latencySamples() const {
    return kFixedLatency + lookaheadSamples() - 1 +
           aiv::TruePeakLimiter::kDetectorDelay + aiv::TruePeakLimiter::kGuard;
  }

  /// How long the output keeps sounding after the input stops, in seconds.
  double tailSeconds() const {
    double tail = 0.0;
    if (getParameter(AIVParameterAddressDelayEnable) > 0.5f) {
      const double fb =
          aiv::clampTo((double)getParameter(AIVParameterAddressDelayFeedback) * 0.01, 0.0, 0.95);
      const double time = std::max(0.001, (double)getParameter(AIVParameterAddressDelayTime));
      // Repeats until the echo has dropped by 60 dB.
      const double repeats = fb > 0.001 ? std::log(0.001) / std::log(fb) : 1.0;
      tail += std::min(30.0, time * std::max(1.0, repeats));
    }
    if (getParameter(AIVParameterAddressReverbEnable) > 0.5f) {
      const double size =
          aiv::clampTo((double)getParameter(AIVParameterAddressReverbSize) * 0.01, 0.0, 1.0);
      tail += 0.3 * std::pow(20.0, size) + 0.05;
    }
    return tail;
  }

  /// Response of the equaliser at `frequency`, in dB (0 when the EQ is off).
  double eqMagnitudeDb(double frequency) const {
    if (getParameter(AIVParameterAddressEQEnable) < 0.5f)
      return 0.0;
    return eqSettings([this](AUParameterAddress a) { return getParameter(a); })
        .magnitudeDb(frequency, mSampleRate);
  }

  /// Latest meter reading (see AIVMeter). Gain meters are in dB, level meters
  /// are linear peak values.
  float meter(int index) const {
    if (index < 0 || index >= AIVMeterCount)
      return 0.0f;
    return mMeter[index].load(std::memory_order_relaxed);
  }

  // MARK: - Rendering (render thread only)

  /// Renders `frameCount` frames, applying scheduled parameter events at the
  /// exact sample they are due.
  void processWithEvents(float *const *in, float *const *out,
                         AUEventSampleTime startTime,
                         AUAudioFrameCount frameCount, int channelCount,
                         const AURenderEvent *events) {
    AUEventSampleTime now = startTime;
    AUAudioFrameCount done = 0;
    const AURenderEvent *event = events;
    float *segIn[aiv::kMaxChannels] = {nullptr, nullptr};
    float *segOut[aiv::kMaxChannels] = {nullptr, nullptr};
    const int nch = std::min(channelCount, aiv::kMaxChannels);

    while (done < frameCount) {
      while (event != nullptr && event->head.eventSampleTime <= now) {
        handleOneEvent(event);
        event = event->head.next;
      }
      AUAudioFrameCount n = frameCount - done;
      if (event != nullptr) {
        const AUEventSampleTime until = event->head.eventSampleTime - now;
        if (until > 0 && (AUAudioFrameCount)until < n)
          n = (AUAudioFrameCount)until;
      }
      for (int c = 0; c < nch; ++c) {
        segIn[c] = in[c] ? in[c] + done : nullptr;
        segOut[c] = out[c] ? out[c] + done : nullptr;
      }
      process(segIn, segOut, n, nch);
      done += n;
      now += n;
    }
    while (event != nullptr) {
      handleOneEvent(event);
      event = event->head.next;
    }
    // Channels beyond stereo pass through untouched.
    for (int c = nch; c < channelCount; ++c)
      if (in[c] && out[c] && in[c] != out[c])
        std::copy_n(in[c], frameCount, out[c]);
  }

  void process(float *const *in, float *const *out, AUAudioFrameCount frameCount,
               int channelCount) {
    const int nch = std::min(channelCount, aiv::kMaxChannels);
    if (!mInitialized || nch < 1 || !in[0] || !out[0])
      return;
    if (nch == 2 && (!in[1] || !out[1]))
      return;

    aiv::ScopedNoDenormals noDenormals;
    if (mResetRequested.exchange(false, std::memory_order_acquire))
      resetState();
    pullParameters();

    const int latency = mLatency;
    const bool gateOn = mLive[AIVParameterAddressGateEnable] > 0.5f;
    const float voiceFloorDb =
        gateOn ? mLive[AIVParameterAddressGateThresh] : -50.0f;

    for (AUAudioFrameCount n = 0; n < frameCount; ++n) {
      float x[aiv::kMaxChannels] = {0.0f, 0.0f};
      float dry[aiv::kMaxChannels] = {0.0f, 0.0f};
      float inPeak = 0.0f;
      for (int c = 0; c < nch; ++c) {
        x[c] = in[c][n];
        dry[c] = mDryDelay[c].process(x[c], latency);
        inPeak = std::max(inPeak, std::fabs(x[c]));
      }
      mInPeak = std::max(mInPeak, inPeak);

      if (!mBypassFade.full()) {
        // Leaving a full bypass: the chain has not seen audio for a while, so
        // clear it and let it run unheard until every delay line and
        // detector is primed. Only then cross-fade it in.
        if (mChainStale) {
          mChainStale = false;
          resetModules();
          mWarmup = latency + (int)(0.05 * mSampleRate);
        }
        float bypass = 1.0f;
        if (mWarmup > 0)
          --mWarmup;
        else
          bypass = mBypassFade.next();
        mPreamp.process(x, nch);
        mGate.process(x, nch);
        mAutoLevel.process(x, nch, mGate.isOpen(), voiceFloorDb);
        mPitch.process(x, nch);
        mDeesser.process(x, nch);
        mEQ.process(x, nch);
        mCompressor.process(x, nch);
        mSaturator.process(x, nch);
        mDelay.process(x, nch);
        mReverb.process(x, nch);
        mLimiter.process(x, nch);

        const float gain = mOutputGain.next();
        for (int c = 0; c < nch; ++c)
          x[c] = x[c] * gain + bypass * (dry[c] - x[c] * gain);
      } else {
        // Fully bypassed: the delayed input, sample-aligned with the wet path.
        mChainStale = true;
        for (int c = 0; c < nch; ++c)
          x[c] = dry[c];
      }

      float outPeak = 0.0f;
      for (int c = 0; c < nch; ++c) {
        out[c][n] = x[c];
        outPeak = std::max(outPeak, std::fabs(x[c]));
      }
      mOutPeak = std::max(mOutPeak, outPeak);

      if (++mMeterCounter >= kMeterInterval) {
        mMeterCounter = 0;
        updateMeters();
      }
    }
  }

private:
  enum { kSlots = 96, kMeterInterval = 64 };
  static constexpr int kFixedLatency =
      aiv::Preamp::kLatency + aiv::Saturator::kLatency;

  void set(AUParameterAddress address, float value) {
    mParam[address].store(value, std::memory_order_relaxed);
  }

  int lookaheadSamples() const {
    const double ms = getParameter(AIVParameterAddressLimiterLookahead);
    const int maxLook =
        (int)(aiv::TruePeakLimiter::kMaxLookaheadMs * 0.001 * mSampleRate) + 2;
    return aiv::clampTo((int)std::lround(ms * 0.001 * mSampleRate), 1, maxLook - 2);
  }

  void handleOneEvent(const AURenderEvent *event) {
    switch (event->head.eventType) {
    case AURenderEventParameter:
    case AURenderEventParameterRamp:
      // Ramps are handled by the modules' own smoothing.
      setParameter(event->parameter.parameterAddress, event->parameter.value);
      break;
    default:
      break;
    }
  }

  template <typename Get> static aiv::EQSettings eqSettings(Get get) {
    aiv::EQSettings s;
    s.lowCutFreq = get(AIVParameterAddressEQLowCutFreq);
    s.lowFreq = get(AIVParameterAddressEQBand1Freq);
    s.lowGain = get(AIVParameterAddressEQBand1Gain);
    s.lowQ = get(AIVParameterAddressEQBand1Q);
    s.midFreq = get(AIVParameterAddressEQBand2Freq);
    s.midGain = get(AIVParameterAddressEQBand2Gain);
    s.midQ = get(AIVParameterAddressEQBand2Q);
    s.highFreq = get(AIVParameterAddressEQBand3Freq);
    s.highGain = get(AIVParameterAddressEQBand3Gain);
    s.highQ = get(AIVParameterAddressEQBand3Q);
    s.highCutFreq = get(AIVParameterAddressCutoff);
    s.highCutResonanceDb = get(AIVParameterAddressResonance);
    // Guard against nonsense from a damaged preset.
    s.lowCutFreq = aiv::clampTo(s.lowCutFreq, 20.0f, 1000.0f);
    s.lowFreq = aiv::clampTo(s.lowFreq, 20.0f, 20000.0f);
    s.midFreq = aiv::clampTo(s.midFreq, 20.0f, 20000.0f);
    s.highFreq = aiv::clampTo(s.highFreq, 20.0f, 20000.0f);
    s.highCutFreq = aiv::clampTo(s.highCutFreq, 20.0f, 20000.0f);
    s.lowGain = aiv::clampTo(s.lowGain, -24.0f, 24.0f);
    s.midGain = aiv::clampTo(s.midGain, -24.0f, 24.0f);
    s.highGain = aiv::clampTo(s.highGain, -24.0f, 24.0f);
    s.lowQ = aiv::clampTo(s.lowQ, 0.1f, 10.0f);
    s.midQ = aiv::clampTo(s.midQ, 0.1f, 10.0f);
    s.highQ = aiv::clampTo(s.highQ, 0.1f, 10.0f);
    return s;
  }

  /// Copies changed parameter values to the render thread's own copy.
  void pullParameters() {
    bool changed = false;
    for (int i = 0; i < kSlots; ++i) {
      const float v = mParam[i].load(std::memory_order_relaxed);
      if (v != mLive[i] && v == v) { // ignore NaN
        mLive[i] = v;
        changed = true;
      }
    }
    if (changed)
      pushParameters();
  }

  static bool on(float v) { return v > 0.5f; }

  /// Hands the current values to the modules.
  void pushParameters() {
    const float *p = mLive;
    const bool smart = on(p[AIVParameterAddressSmartEnable]);

    mPreamp.setParameters(p[AIVParameterAddressInputGain],
                          p[AIVParameterAddressSaturation],
                          on(p[AIVParameterAddressPhaseInvert]), smart);

    mGate.setParameters(
        p[AIVParameterAddressGateThresh], p[AIVParameterAddressGateRange],
        p[AIVParameterAddressGateAttack], p[AIVParameterAddressGateHold],
        p[AIVParameterAddressGateRelease], p[AIVParameterAddressGateHysteresis]);
    mGate.setEnabled(on(p[AIVParameterAddressGateEnable]));

    mAutoLevel.setParameters(p[AIVParameterAddressAutoLevelTarget],
                             p[AIVParameterAddressAutoLevelRange],
                             p[AIVParameterAddressAutoLevelSpeed]);
    mAutoLevel.setEnabled(on(p[AIVParameterAddressAutoLevelEnable]));

    mPitch.setParameters(p[AIVParameterAddressPitchAmount],
                         p[AIVParameterAddressPitchSpeed]);
    mPitch.setEnabled(on(p[AIVParameterAddressPitchEnable]));

    mDeesser.setParameters(
        p[AIVParameterAddressDeesserThresh], p[AIVParameterAddressDeesserFreq],
        p[AIVParameterAddressDeesserRatio], p[AIVParameterAddressDeesserRange]);
    mDeesser.setEnabled(on(p[AIVParameterAddressDeesserEnable]));

    mEQ.setSettings(eqSettings([p](AUParameterAddress a) { return p[a]; }));
    mEQ.setSmart(smart);
    mEQ.setEnabled(on(p[AIVParameterAddressEQEnable]));

    mCompressor.setParameters(
        p[AIVParameterAddressCompThresh], p[AIVParameterAddressCompRatio],
        p[AIVParameterAddressCompAttack], p[AIVParameterAddressCompRelease],
        p[AIVParameterAddressCompMakeup],
        on(p[AIVParameterAddressCompAutoMakeup]));
    mCompressor.setEnabled(on(p[AIVParameterAddressCompEnable]));

    mSaturator.setParameters(p[AIVParameterAddressSatDrive],
                             p[AIVParameterAddressSatType] > 0.5f ? 1 : 0);
    mSaturator.setSmart(smart);
    mSaturator.setEnabled(on(p[AIVParameterAddressSatEnable]));

    mDelay.setParameters(p[AIVParameterAddressDelayTime],
                         p[AIVParameterAddressDelayFeedback],
                         p[AIVParameterAddressDelayMix]);
    mDelay.setEnabled(on(p[AIVParameterAddressDelayEnable]));

    mReverb.setParameters(p[AIVParameterAddressReverbSize],
                          p[AIVParameterAddressReverbDamp],
                          p[AIVParameterAddressReverbMix]);
    mReverb.setEnabled(on(p[AIVParameterAddressReverbEnable]));

    mLimiter.setParameters(p[AIVParameterAddressLimiterCeiling],
                           p[AIVParameterAddressLimiterLookahead], 100.0f);
    mLimiter.setEnabled(on(p[AIVParameterAddressLimiterEnable]));

    mOutputGain.set(aiv::clampTo(p[AIVParameterAddressGain], 0.0f, 2.0f));
    mBypassFade.set(on(p[AIVParameterAddressBypass]));
    mLatency = kFixedLatency + mLimiter.latency();
  }

  void snapParameters() {
    mPreamp.snapParameters();
    mGate.snapParameters();
    mAutoLevel.snapParameters();
    mPitch.snapParameters();
    mDeesser.snapParameters();
    mEQ.snapParameters();
    mCompressor.snapParameters();
    mSaturator.snapParameters();
    mDelay.snapParameters();
    mReverb.snapParameters();
    mLimiter.snapParameters();
    mOutputGain.snap();
    mBypassFade.snap();
  }

  void resetState() {
    resetModules();
    for (auto &d : mDryDelay)
      d.reset();
    mInPeak = mOutPeak = 0.0f;
    mWarmup = 0;
    mChainStale = false;
  }

  void resetModules() {
    mPreamp.reset();
    mGate.reset();
    mAutoLevel.reset();
    mPitch.reset();
    mDeesser.reset();
    mEQ.reset();
    mCompressor.reset();
    mSaturator.reset();
    mDelay.reset();
    mReverb.reset();
    mLimiter.reset();
  }

  void publish(int index, float value) {
    mMeter[index].store(value, std::memory_order_relaxed);
  }

  /// Gain meters jump to a new reduction at once and fall back slowly, so a
  /// UI polling at 30 Hz still sees short events.
  void publishHeld(int index, float value) {
    float &held = mHeld[index];
    held = std::fabs(value) > std::fabs(held) ? value : value + mMeterRelease * (held - value);
    if (std::fabs(held) < 0.01f)
      held = 0.0f;
    publish(index, held);
  }

  void updateMeters() {
    publishHeld(AIVMeterInputPeak, mInPeak);
    publishHeld(AIVMeterOutputPeak, mOutPeak);
    mInPeak = mOutPeak = 0.0f;
    publishHeld(AIVMeterGateReduction, mGate.reductionDb());
    publish(AIVMeterAutoLevelGain, mAutoLevel.gainDb());
    publishHeld(AIVMeterDeesserReduction, mDeesser.reductionDb());
    publishHeld(AIVMeterCompReduction, mCompressor.reductionDb());
    publishHeld(AIVMeterLimiterReduction, mLimiter.reductionDb());
    publish(AIVMeterMudCut, mEQ.mudCutDb());
    publish(AIVMeterDriveDamping, mSaturator.dampingDb());
    publish(AIVMeterSmartPad, mPreamp.padDb());
  }

  // Parameter transport.
  std::atomic<float> mParam[kSlots];
  float mLive[kSlots] = {0};
  std::atomic<float> mMeter[AIVMeterCount];
  float mHeld[AIVMeterCount] = {0};
  std::atomic<bool> mResetRequested{false};

  double mSampleRate = 44100.0;
  int mChannelCount = 2;
  AUAudioFrameCount mMaxFramesToRender = 1024;
  bool mInitialized = false;

  // The chain.
  aiv::Preamp mPreamp;
  aiv::NoiseGate mGate;
  aiv::AutoLevel mAutoLevel;
  aiv::PitchShifter mPitch;
  aiv::DeEsser mDeesser;
  aiv::Equalizer mEQ;
  aiv::FETCompressor mCompressor;
  aiv::Saturator mSaturator;
  aiv::EchoDelay mDelay;
  aiv::FDNReverb mReverb;
  aiv::TruePeakLimiter mLimiter;

  // Output stage.
  aiv::FixedDelay mDryDelay[aiv::kMaxChannels];
  aiv::Smoother mOutputGain;
  aiv::Fade mBypassFade;
  int mWarmup = 0;
  bool mChainStale = false;
  int mLatency = kFixedLatency;

  // Metering.
  float mInPeak = 0.0f, mOutPeak = 0.0f, mMeterRelease = 0.0f;
  int mMeterCounter = 0;
};
