//
//  AIVDSPClasses.hpp
//  AIV Vocal Chain
//
//  The signal-processing building blocks of the chain. Everything in this file
//  is plain C++ with no Apple dependencies, so it can be compiled and measured
//  off-device (see LogicAIV/Tests).
//
//  Conventions
//  -----------
//  * Every module works on one frame at a time: `process(float *frame, int nch)`
//    with 1 or 2 channels. Dynamics modules are stereo-linked (one detector,
//    one gain for both channels) so the image never shifts.
//  * `prepare(sampleRate)` allocates. Nothing allocates while rendering.
//  * Setters only store targets and coefficients. Audible values are smoothed
//    inside the module, so parameters can be automated without zipper noise.
//  * Modules that can be switched on and off fade over a few milliseconds
//    instead of switching, and keep their delay constant in both states, so
//    the latency reported to the host never depends on what is enabled.
//

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace aiv {

constexpr double kPi = 3.14159265358979323846;
constexpr int kMaxChannels = 2;

// MARK: - Small helpers

inline float dbToLin(float db) { return std::exp(db * 0.11512925464970229f); }
inline float linToDb(float lin) {
  return 8.685889638065035f * std::log(std::max(lin, 1.0e-9f));
}
template <typename T> inline T clampTo(T v, T lo, T hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}
inline int nextPow2(int v) {
  int p = 1;
  while (p < v)
    p <<= 1;
  return p;
}
/// One-pole coefficient for a time constant in milliseconds.
inline float timeCoef(double ms, double sampleRate) {
  if (ms <= 0.0)
    return 0.0f;
  return (float)std::exp(-1.0 / (0.001 * ms * sampleRate));
}

/// Turns on flush-to-zero for the lifetime of the object, so decaying filter
/// and reverb tails never fall into (very slow) denormal arithmetic.
class ScopedNoDenormals {
public:
  ScopedNoDenormals() {
#if defined(__SSE__)
    mSaved = _mm_getcsr();
    _mm_setcsr(mSaved | 0x8040); // FTZ | DAZ
#elif defined(__aarch64__)
    uint64_t fpcr;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    mSaved = fpcr;
    fpcr |= (1ull << 24); // FZ
    __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr));
#endif
  }
  ~ScopedNoDenormals() {
#if defined(__SSE__)
    _mm_setcsr((unsigned int)mSaved);
#elif defined(__aarch64__)
    uint64_t fpcr = mSaved;
    __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr));
#endif
  }

private:
  uint64_t mSaved = 0;
};

/// One-pole smoother. Settles exactly (no residual drift once on target).
struct Smoother {
  float value = 0.0f, target = 0.0f, coef = 0.0f;
  void prepare(double ms, double sampleRate) {
    coef = timeCoef(ms, sampleRate);
  }
  void set(float t) { target = t; }
  void snap(float t) { value = target = t; }
  void snap() { value = target; }
  inline float next() {
    value = target + coef * (value - target);
    if (std::fabs(value - target) < 1.0e-7f)
      value = target;
    return value;
  }
  bool settled() const { return value == target; }
};

/// Linear 0..1 fade used to switch modules in and out without clicks.
struct Fade {
  float value = 0.0f, target = 0.0f, step = 1.0f;
  void prepare(double ms, double sampleRate) {
    step = (float)(1.0 / std::max(1.0, 0.001 * ms * sampleRate));
  }
  void set(bool on) { target = on ? 1.0f : 0.0f; }
  void snap() { value = target; }
  bool idle() const { return value == 0.0f && target == 0.0f; }
  bool full() const { return value == 1.0f && target == 1.0f; }
  inline float next() {
    if (value < target)
      value = std::min(target, value + step);
    else if (value > target)
      value = std::max(target, value - step);
    return value;
  }
};

/// Equal-power dry/wet gains for a 0..1 mix.
inline void mixGains(float mix, float &dry, float &wet) {
  const float a = clampTo(mix, 0.0f, 1.0f) * 1.5707963f;
  dry = std::cos(a);
  wet = std::sin(a);
}

/// Fixed integer delay used to keep bypassed paths time-aligned.
class FixedDelay {
public:
  void prepare(int maxDelay) {
    mBuf.assign((size_t)nextPow2(maxDelay + 2), 0.0f);
    mMask = (int)mBuf.size() - 1;
    mWrite = 0;
  }
  void reset() { std::fill(mBuf.begin(), mBuf.end(), 0.0f); }
  inline float process(float x, int delay) {
    mBuf[(size_t)mWrite] = x;
    const float y = mBuf[(size_t)((mWrite - delay) & mMask)];
    mWrite = (mWrite + 1) & mMask;
    return y;
  }

private:
  std::vector<float> mBuf;
  int mMask = 0, mWrite = 0;
};

// MARK: - Filters

/// Zero-delay-feedback state variable filter (trapezoidal / TPT form).
/// Used for the cut filters and every sidechain: it stays stable and
/// well-behaved while its cutoff is being moved.
class SVF {
public:
  enum Type { LowPass, HighPass, BandPass };

  void set(Type type, double freq, double q, double sampleRate) {
    mType = type;
    freq = clampTo(freq, 5.0, 0.49 * sampleRate);
    q = std::max(q, 0.05);
    mG = std::tan(kPi * freq / sampleRate);
    mK = 1.0 / q;
    mA1 = 1.0 / (1.0 + mG * (mG + mK));
    mA2 = mG * mA1;
    mA3 = mG * mA2;
  }
  void reset() { mIc1 = mIc2 = 0.0; }

  inline double process(double x) {
    const double v3 = x - mIc2;
    const double v1 = mA1 * mIc1 + mA2 * v3;
    const double v2 = mIc2 + mA2 * mIc1 + mA3 * v3;
    mIc1 = 2.0 * v1 - mIc1;
    mIc2 = 2.0 * v2 - mIc2;
    switch (mType) {
    case LowPass:
      return v2;
    case HighPass:
      return x - mK * v1 - v2;
    default:
      return mK * v1; // unity gain at the centre frequency
    }
  }

  /// All three responses of the same filter at once.
  inline void processAll(double x, double &low, double &band, double &high) {
    const double v3 = x - mIc2;
    const double v1 = mA1 * mIc1 + mA2 * v3;
    const double v2 = mIc2 + mA2 * mIc1 + mA3 * v3;
    mIc1 = 2.0 * v1 - mIc1;
    mIc2 = 2.0 * v2 - mIc2;
    low = v2;
    band = mK * v1;
    high = x - mK * v1 - v2;
  }

  /// Linear magnitude at `freq`, for response displays.
  static double magnitude(Type type, double cutoff, double q, double freq,
                          double sampleRate) {
    cutoff = clampTo(cutoff, 5.0, 0.49 * sampleRate);
    freq = clampTo(freq, 0.1, 0.4999 * sampleRate);
    const double k = 1.0 / std::max(q, 0.05);
    const double w = std::tan(kPi * freq / sampleRate) /
                     std::tan(kPi * cutoff / sampleRate);
    const double re = 1.0 - w * w, im = k * w;
    const double den = std::sqrt(re * re + im * im);
    switch (type) {
    case LowPass:
      return 1.0 / den;
    case HighPass:
      return w * w / den;
    default:
      return k * w / den;
    }
  }

private:
  Type mType = LowPass;
  double mG = 0.0, mK = 1.0, mA1 = 0.0, mA2 = 0.0, mA3 = 0.0;
  double mIc1 = 0.0, mIc2 = 0.0;
};

struct BiquadCoefs {
  double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;

  double magnitude(double freq, double sampleRate) const {
    const double w = 2.0 * kPi * freq / sampleRate;
    const double c1 = std::cos(w), s1 = std::sin(w);
    const double c2 = std::cos(2.0 * w), s2 = std::sin(2.0 * w);
    const double nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2);
    const double dr = 1.0 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
    return std::sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
  }
};

/// EQ band designs whose magnitude matches the analog prototype all the way
/// to Nyquist. A plain bilinear design squeezes ("cramps") bells and shelves
/// in the top octave at 44.1/48 kHz, which is exactly where a vocal "air"
/// boost lives. Here the poles come from the impulse-invariant mapping and
/// the zeros are solved so the response is exact at DC, at the band's own
/// frequency and at Nyquist (after M. Vicanek, "Matched Second Order Digital
/// Filters").
namespace eqdesign {

enum BandType { Bell, LowShelf, HighShelf };

struct Analog {
  double n2, n1, n0; // numerator   n2 s^2 + n1 s + n0
  double wp, qp;     // denominator s^2 + (wp/qp) s + wp^2
  double mag2(double w) const {
    const double nr = n0 - n2 * w * w, ni = n1 * w;
    const double dr = wp * wp - w * w, di = wp * w / qp;
    return (nr * nr + ni * ni) / (dr * dr + di * di);
  }
};

inline Analog prototype(BandType type, double w0, double q, double gainDb) {
  const double A = std::pow(10.0, gainDb / 40.0);
  const double sA = std::sqrt(A);
  switch (type) {
  case LowShelf:
    return {1.0, sA * w0 / q, A * w0 * w0, w0 / sA, q};
  case HighShelf:
    return {A * A, A * sA * w0 / q, A * w0 * w0, w0 * sA, q};
  default:
    return {1.0, A * w0 / q, w0 * w0, w0, A * q};
  }
}

inline BiquadCoefs design(BandType type, double freq, double q, double gainDb,
                          double sampleRate) {
  BiquadCoefs c;
  if (std::fabs(gainDb) < 1.0e-4)
    return c; // exactly flat
  freq = clampTo(freq, 10.0, 0.45 * sampleRate);
  q = clampTo(q, 0.1, 10.0);
  const double w0 = 2.0 * kPi * freq / sampleRate;

  // Design whichever of boost/cut keeps the poles low and sharp (that is the
  // case the pole mapping is accurate for) and invert it for the other. The
  // sections are minimum phase, so the inverse is stable, and boost and cut
  // become exact mirror images of each other.
  const bool designCut = (type == HighShelf);
  const bool invert = designCut ? gainDb > 0.0 : gainDb < 0.0;
  const Analog p =
      prototype(type, w0, q, designCut ? -std::fabs(gainDb) : std::fabs(gainDb));

  // Poles: impulse invariance.
  const double d = 1.0 / (2.0 * p.qp);
  const double e = std::exp(-d * p.wp);
  c.a1 = (d <= 1.0)
             ? -2.0 * e * std::cos(std::sqrt(1.0 - d * d) * p.wp)
             : -2.0 * e * std::cosh(std::sqrt(d * d - 1.0) * p.wp);
  c.a2 = e * e;

  // Zeros: match |H|^2 at DC, at w0 and at Nyquist.
  const double A0 = (1.0 + c.a1 + c.a2) * (1.0 + c.a1 + c.a2);
  const double A1 = (1.0 - c.a1 + c.a2) * (1.0 - c.a1 + c.a2);
  const double A2 = -4.0 * c.a2;
  const double phi1 = std::sin(0.5 * w0) * std::sin(0.5 * w0);
  const double phi0 = 1.0 - phi1;
  const double phi2 = 4.0 * phi0 * phi1;
  const double B0 = A0 * p.mag2(0.0);
  const double B1 = A1 * p.mag2(kPi);
  double B2 = (p.mag2(w0) * (A0 * phi0 + A1 * phi1 + A2 * phi2) - B0 * phi0 -
               B1 * phi1) /
              phi2;
  const double sB0 = std::sqrt(std::max(B0, 0.0));
  const double sB1 = std::sqrt(std::max(B1, 0.0));
  const double W = 0.5 * (sB0 + sB1);
  B2 = std::max(B2, -W * W); // keep the zeros realisable
  c.b0 = 0.5 * (W + std::sqrt(W * W + B2));
  c.b1 = 0.5 * (sB0 - sB1);
  c.b2 = (c.b0 > 1.0e-12) ? -B2 / (4.0 * c.b0) : 0.0;

  if (invert) {
    BiquadCoefs inv;
    inv.b0 = 1.0 / c.b0;
    inv.b1 = c.a1 / c.b0;
    inv.b2 = c.a2 / c.b0;
    inv.a1 = c.b1 / c.b0;
    inv.a2 = c.b2 / c.b0;
    return inv;
  }
  return c;
}

} // namespace eqdesign

/// Biquad section, transposed direct form II.
class Biquad {
public:
  BiquadCoefs coefs;
  void reset() { mZ1 = mZ2 = 0.0; }
  inline double process(double x) {
    const double y = coefs.b0 * x + mZ1;
    mZ1 = coefs.b1 * x - coefs.a1 * y + mZ2;
    mZ2 = coefs.b2 * x - coefs.a2 * y;
    return y;
  }

private:
  double mZ1 = 0.0, mZ2 = 0.0;
};

// MARK: - Oversampling

/// One 2x stage built on a linear-phase half-band FIR. Half of a half-band
/// filter's taps are zero, so only the other half is ever multiplied.
class HalfbandStage {
public:
  /// `numTaps` must be of the form 4k + 3.
  void design(int numTaps, double attenuationDb) {
    mM = (numTaps - 1) / 2;
    const int L = (numTaps + 1) / 2;
    mCoefs.assign((size_t)L, 0.0f);
    const double beta = attenuationDb > 50.0
                            ? 0.1102 * (attenuationDb - 8.7)
                            : 0.5842 * std::pow(attenuationDb - 21.0, 0.4) +
                                  0.07886 * (attenuationDb - 21.0);
    std::vector<double> h((size_t)L);
    double sum = 0.0;
    for (int i = 0; i < L; ++i) {
      const int n = 2 * i;
      const double x = 0.5 * (n - mM);
      const double sinc = std::sin(kPi * x) / (kPi * x);
      const double r = (double)(n - mM) / (double)mM;
      const double win =
          bessel0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / bessel0(beta);
      h[(size_t)i] = 0.5 * sinc * win;
      sum += h[(size_t)i];
    }
    for (int i = 0; i < L; ++i)
      mCoefs[(size_t)i] = (float)(h[(size_t)i] * 0.5 / sum);

    mUp.assign((size_t)nextPow2(L + 1), 0.0f);
    mUpMask = (int)mUp.size() - 1;
    mDown.assign((size_t)nextPow2(numTaps + 2), 0.0f);
    mDownMask = (int)mDown.size() - 1;
    reset();
  }

  void reset() {
    std::fill(mUp.begin(), mUp.end(), 0.0f);
    std::fill(mDown.begin(), mDown.end(), 0.0f);
    mUpPos = mDownPos = 0;
  }

  /// Group delay of one direction, in samples at the higher rate.
  int groupDelay() const { return mM; }

  inline void up(float x, float &y0, float &y1) {
    mUp[(size_t)mUpPos] = x;
    const int L = (int)mCoefs.size();
    float acc = 0.0f;
    for (int i = 0; i < L; ++i)
      acc += mCoefs[(size_t)i] * mUp[(size_t)((mUpPos - i) & mUpMask)];
    y0 = 2.0f * acc;
    y1 = mUp[(size_t)((mUpPos - (mM - 1) / 2) & mUpMask)];
    mUpPos = (mUpPos + 1) & mUpMask;
  }

  inline float down(float x0, float x1) {
    mDown[(size_t)mDownPos] = x0;
    const int L = (int)mCoefs.size();
    float acc = 0.5f * mDown[(size_t)((mDownPos - mM) & mDownMask)];
    for (int i = 0; i < L; ++i)
      acc += mCoefs[(size_t)i] * mDown[(size_t)((mDownPos - 2 * i) & mDownMask)];
    mDownPos = (mDownPos + 1) & mDownMask;
    mDown[(size_t)mDownPos] = x1;
    mDownPos = (mDownPos + 1) & mDownMask;
    return acc;
  }

private:
  static double bessel0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; ++k) {
      term *= (x / (2.0 * k)) * (x / (2.0 * k));
      sum += term;
      if (term < 1.0e-12 * sum)
        break;
    }
    return sum;
  }

  std::vector<float> mCoefs, mUp, mDown;
  int mM = 0, mUpMask = 0, mDownMask = 0, mUpPos = 0, mDownPos = 0;
};

/// 4x oversampling wrapper for the nonlinear stages. Two cascaded half-band
/// stages: a steep one at 1x<->2x that is flat to 20 kHz at 44.1 kHz, and a
/// short one at 2x<->4x where the transition band is wide.
class Oversampler4x {
public:
  void prepare() {
    mStage1.design(79, 64.0);
    mStage2.design(19, 70.0);
    reset();
  }
  void reset() {
    mStage1.reset();
    mStage2.reset();
    mZ0 = mZ1 = 0.0f;
  }
  /// Round-trip latency in samples at the base rate. The two extra samples at
  /// 4x make it a whole number.
  static constexpr int kLatency = 39 + (9 * 2 + 2) / 4;

  template <typename Shaper> inline float process(float x, Shaper &&shape) {
    float a0, a1, b[4];
    mStage1.up(x, a0, a1);
    mStage2.up(a0, b[0], b[1]);
    mStage2.up(a1, b[2], b[3]);
    for (int i = 0; i < 4; ++i)
      b[i] = shape(b[i]);
    const float c0 = mStage2.down(mZ0, mZ1);
    const float c1 = mStage2.down(b[0], b[1]);
    mZ0 = b[2];
    mZ1 = b[3];
    return mStage1.down(c0, c1);
  }

private:
  HalfbandStage mStage1, mStage2;
  float mZ0 = 0.0f, mZ1 = 0.0f;
};

/// Output trim for a saturation curve, tabulated against drive. The trim is
/// chosen so a -18 dBFS RMS signal (nominal vocal level) leaves the stage as
/// loud as it went in: turning the drive up changes the tone and rounds the
/// peaks, it does not act as a volume knob.
class LoudnessTrim {
public:
  template <typename Curve> void build(float maxDriveDb, Curve &&curve) {
    mStep = maxDriveDb / (float)(kPoints - 1);
    const float ref = 0.178f; // peak of a -18 dBFS RMS sine
    for (int i = 0; i < kPoints; ++i) {
      const float drive = dbToLin(mStep * (float)i);
      double sum = 0.0, sumSq = 0.0;
      const int n = 256;
      for (int k = 0; k < n; ++k) {
        const double y = curve(drive * ref * (float)std::sin(2.0 * kPi * (k + 0.5) / n));
        sum += y;
        sumSq += y * y;
      }
      const double mean = sum / n;
      const double rms = std::sqrt(std::max(1.0e-12, sumSq / n - mean * mean));
      mTable[(size_t)i] = (float)((ref / std::sqrt(2.0)) / rms);
    }
  }
  inline float at(float driveDb) const {
    const float pos = clampTo(driveDb / mStep, 0.0f, (float)(kPoints - 1) - 0.001f);
    const int i = (int)pos;
    const float f = pos - (float)i;
    return mTable[(size_t)i] + f * (mTable[(size_t)i + 1] - mTable[(size_t)i]);
  }

private:
  static constexpr int kPoints = 33;
  std::array<float, kPoints> mTable{};
  float mStep = 1.0f;
};

// MARK: - Preamp

/// Input trim, polarity and "colour": a 4x-oversampled tanh stage whose drive
/// follows the Saturation amount. At 0 % the stage is exactly linear.
class Preamp {
public:
  static constexpr int kLatency = Oversampler4x::kLatency;

  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    for (int c = 0; c < kMaxChannels; ++c) {
      mOS[c].prepare();
      mDelay[c].prepare(kLatency);
    }
    mGain.prepare(15.0, sampleRate);
    mPolarity.prepare(5.0, sampleRate);
    mAmount.prepare(30.0, sampleRate);
    mColour.prepare(10.0, sampleRate);
    mPadRelease = timeCoef(700.0, sampleRate);
    mPadAttack = timeCoef(1.0, sampleRate);
    mTrim.build(kMaxDriveDb, [](float v) { return std::tanh(v); });
    reset();
  }

  void reset() {
    for (int c = 0; c < kMaxChannels; ++c) {
      mOS[c].reset();
      mDelay[c].reset();
    }
    mGain.snap();
    mPolarity.snap();
    mAmount.snap();
    mColour.snap();
    mPeak = 0.0f;
    mPad = 1.0f;
  }

  void setParameters(float gainDb, float saturationPct, bool invert,
                     bool smartPad) {
    mGain.set(dbToLin(clampTo(gainDb, -60.0f, 30.0f)));
    mPolarity.set(invert ? -1.0f : 1.0f);
    const float s = clampTo(saturationPct * 0.01f, 0.0f, 1.0f);
    mAmount.set(s);
    mColour.set(s > 0.0f);
    mSmartPad = smartPad;
  }

  void snapParameters() {
    mGain.snap();
    mPolarity.snap();
    mAmount.snap();
    mColour.snap();
  }

  /// Current smart-pad attenuation in dB (0 or negative).
  float padDb() const { return linToDb(mPad); }

  inline void process(float *x, int nch) {
    const float g = mGain.next() * mPolarity.next();
    const float amount = mAmount.next();
    const float colour = mColour.next();

    float peak = 0.0f;
    for (int c = 0; c < nch; ++c) {
      x[c] *= g;
      peak = std::max(peak, std::fabs(x[c]));
    }

    if (mColour.idle()) {
      mPad = 1.0f;
      for (int c = 0; c < nch; ++c)
        x[c] = mDelay[c].process(x[c], kLatency);
      return;
    }

    // Smart pad: when the input runs hotter than -3 dBFS, ease it back so the
    // Saturation knob sets the character instead of the recording level.
    mPeak = peak > mPeak ? peak : peak + mPadRelease * (mPeak - peak);
    float padTarget = 1.0f;
    if (mSmartPad && mPeak > 0.7079f)
      padTarget = 0.7079f / mPeak;
    const float pc = padTarget < mPad ? mPadAttack : mPadRelease;
    mPad = padTarget + pc * (mPad - padTarget);

    // Drive rises to +18 dB; the trim keeps the loudness where it was.
    const float driveDb = kMaxDriveDb * amount;
    const float drive = dbToLin(driveDb);
    const float trim = mTrim.at(driveDb);
    const float q = 1.0f - amount;
    const float wet = (1.0f - q * q * q * q) * colour;
    const float pad = mPad;
    for (int c = 0; c < nch; ++c) {
      const float dry = mDelay[c].process(x[c], kLatency);
      const float sat = mOS[c].process(x[c] * pad, [drive, trim](float v) {
        return std::tanh(drive * v) * trim;
      });
      x[c] = dry + wet * (sat - dry);
    }
  }

private:
  static constexpr float kMaxDriveDb = 18.0f;
  double mSampleRate = 44100.0;
  Oversampler4x mOS[kMaxChannels];
  FixedDelay mDelay[kMaxChannels];
  LoudnessTrim mTrim;
  Smoother mGain, mPolarity, mAmount;
  Fade mColour;
  bool mSmartPad = true;
  float mPeak = 0.0f, mPad = 1.0f, mPadAttack = 0.0f, mPadRelease = 0.0f;
};

// MARK: - Noise gate

/// Downward gate/expander with hysteresis and hold. The detector listens
/// through a 70 Hz high-pass so rumble and stand noise cannot hold it open,
/// and the release fades in dB so tails die away evenly.
class NoiseGate {
public:
  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    for (auto &f : mSidechain)
      f.set(SVF::HighPass, 70.0, 0.707, sampleRate);
    mEnvRelease = timeCoef(12.0, sampleRate);
    mEnable.prepare(10.0, sampleRate);
    reset();
  }

  void reset() {
    for (auto &f : mSidechain)
      f.reset();
    mEnv = 0.0f;
    mOpen = false;
    mHoldCounter = 0;
    mLogGain = mLogRange;
    mEnable.snap();
  }

  void setParameters(float thresholdDb, float rangeDb, float attackMs,
                     float holdMs, float releaseMs, float hysteresisDb) {
    mOpenThreshold = dbToLin(thresholdDb);
    mCloseThreshold = dbToLin(thresholdDb - std::max(0.0f, hysteresisDb));
    mLogRange = std::min(0.0f, rangeDb) * 0.11512925464970229f;
    // The knob values are the time to get ~95 % of the way there.
    mAttack = timeCoef(std::max(0.01f, attackMs) / 3.0, mSampleRate);
    mRelease = timeCoef(std::max(1.0f, releaseMs) / 3.0, mSampleRate);
    mHoldSamples = (int)(std::max(0.0f, holdMs) * 0.001 * mSampleRate);
  }
  void setEnabled(bool on) { mEnable.set(on); }
  void snapParameters() { mEnable.snap(); }

  bool isOpen() const { return mOpen; }
  bool isActive() const { return !mEnable.idle(); }
  /// Applied attenuation in dB (0 or negative).
  float reductionDb() const {
    return mEnable.idle() ? 0.0f : mLogGain * 8.685889638f * mEnable.value;
  }

  inline void process(float *x, int nch) {
    const float fade = mEnable.next();
    if (mEnable.idle()) {
      mOpen = true;
      mLogGain = 0.0f;
      return;
    }

    float level = 0.0f;
    for (int c = 0; c < nch; ++c)
      level = std::max(level,
                       (float)std::fabs(mSidechain[c].process((double)x[c])));
    mEnv = level > mEnv ? level : level + mEnvRelease * (mEnv - level);

    if (mOpen) {
      if (mEnv < mCloseThreshold) {
        if (++mHoldCounter > mHoldSamples)
          mOpen = false;
      } else {
        mHoldCounter = 0;
      }
    } else if (mEnv > mOpenThreshold) {
      mOpen = true;
      mHoldCounter = 0;
    }

    if (mOpen) {
      if (mLogGain < 0.0f) {
        // Open linearly in gain: fast and click-free from any depth.
        float g = std::exp(mLogGain);
        g = 1.0f + mAttack * (g - 1.0f);
        mLogGain = g > 0.9999f ? 0.0f : std::log(g);
      }
    } else if (mLogGain != mLogRange) {
      mLogGain = mLogRange + mRelease * (mLogGain - mLogRange);
      if (std::fabs(mLogGain - mLogRange) < 1.0e-4f)
        mLogGain = mLogRange;
    }

    const float gain = 1.0f + fade * (std::exp(mLogGain) - 1.0f);
    for (int c = 0; c < nch; ++c)
      x[c] *= gain;
  }

private:
  double mSampleRate = 44100.0;
  SVF mSidechain[kMaxChannels];
  Fade mEnable;
  float mOpenThreshold = 0.01f, mCloseThreshold = 0.005f;
  float mLogRange = -2.3f, mLogGain = 0.0f;
  float mAttack = 0.0f, mRelease = 0.0f, mEnvRelease = 0.0f, mEnv = 0.0f;
  int mHoldSamples = 0, mHoldCounter = 0;
  bool mOpen = false;
};

// MARK: - Auto level

/// Vocal rider. Measures the RMS level of the voice (not of the pauses) and
/// slowly rides the gain towards the target, like a hand on a fader. The gain
/// is frozen whenever the singer stops, so breaths and room noise are never
/// pulled up.
class AutoLevel {
public:
  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    for (auto &f : mWeight)
      f.set(SVF::HighPass, 100.0, 0.707, sampleRate);
    mFastCoef = timeCoef(25.0, sampleRate);
    mSlowCoef = timeCoef(180.0, sampleRate);
    mGainSmooth.prepare(8.0, sampleRate);
    mEnable.prepare(20.0, sampleRate);
    reset();
  }

  void reset() {
    for (auto &f : mWeight)
      f.reset();
    mFastMs = mSlowMs = 0.0f;
    mGainDb = 0.0f;
    mGainSmooth.snap(1.0f);
    mCounter = 0;
    mPrimed = false;
    mEnable.snap();
  }

  void setParameters(float targetDb, float rangeDb, float speedPct) {
    mTargetDb = targetDb;
    mRangeDb = clampTo(rangeDb, 0.0f, 40.0f);
    // 0 % = a slow 2.5 s ride, 100 % = a quick 120 ms leveller.
    const double tau =
        2500.0 * std::pow(120.0 / 2500.0, clampTo(speedPct, 0.0f, 100.0f) * 0.01);
    const double blockRate = mSampleRate / kBlock;
    mDownCoef = timeCoef(tau, blockRate);
    mUpCoef = timeCoef(tau * 2.0, blockRate);
  }
  void setEnabled(bool on) { mEnable.set(on); }
  void snapParameters() { mEnable.snap(); }

  /// Gain currently applied, in dB.
  float gainDb() const { return mEnable.idle() ? 0.0f : mGainDb * mEnable.value; }

  /// `gateOpen` and `floorDb` describe what counts as "the singer is singing".
  inline void process(float *x, int nch, bool gateOpen, float floorDb) {
    const float fade = mEnable.next();
    if (mEnable.idle())
      return;

    float ms = 0.0f;
    for (int c = 0; c < nch; ++c) {
      const float w = (float)mWeight[c].process((double)x[c]);
      ms += w * w;
    }
    ms /= (float)nch;
    mFastMs = ms + mFastCoef * (mFastMs - ms);

    if (++mCounter >= kBlock) {
      mCounter = 0;
      const float fastDb = 0.5f * linToDb(mFastMs + 1.0e-12f);
      mActive = gateOpen && fastDb > floorDb;
    }
    if (mActive) {
      if (!mPrimed) {
        mSlowMs = mFastMs;
        mPrimed = true;
      }
      mSlowMs = ms + mSlowCoef * (mSlowMs - ms);
    }
    if (mCounter == 0 && mActive) {
      const float levelDb = 0.5f * linToDb(mSlowMs + 1.0e-12f);
      const float wanted = clampTo(mTargetDb - levelDb, -mRangeDb, mRangeDb);
      const float c = wanted > mGainDb ? mUpCoef : mDownCoef;
      mGainDb = wanted + c * (mGainDb - wanted);
      mGainSmooth.set(dbToLin(mGainDb));
    }

    const float gain = 1.0f + fade * (mGainSmooth.next() - 1.0f);
    for (int c = 0; c < nch; ++c)
      x[c] *= gain;
  }

private:
  static constexpr int kBlock = 16;
  double mSampleRate = 44100.0;
  SVF mWeight[kMaxChannels];
  Smoother mGainSmooth;
  Fade mEnable;
  float mTargetDb = -18.0f, mRangeDb = 12.0f;
  float mFastCoef = 0.0f, mSlowCoef = 0.0f, mUpCoef = 0.0f, mDownCoef = 0.0f;
  float mFastMs = 0.0f, mSlowMs = 0.0f, mGainDb = 0.0f;
  int mCounter = 0;
  bool mActive = false, mPrimed = false;
};

// MARK: - Pitch shifter

/// Time-domain pitch shifter (two crossfading delay taps) with
/// waveform-aligned splicing: every time a tap jumps, it is placed where the
/// waveform lines up with the tap that is still playing. On a voice that
/// removes most of the warble and comb-filtering a plain two-tap shifter has.
class PitchShifter {
public:
  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    mMaxLag = (int)(sampleRate / 70.0); // lowest pitch we align to
    mCompare = (int)(sampleRate * 0.012);
    const int needed =
        (int)(sampleRate * 0.085) + mMaxLag + mCompare + 64;
    mSize = nextPow2(needed);
    mMask = mSize - 1;
    for (auto &b : mBuf)
      b.assign((size_t)mSize, 0.0f);
    mMono.assign((size_t)mSize, 0.0f);
    mWindow.prepare(60.0, sampleRate);
    mRatio.prepare(30.0, sampleRate);
    mEnable.prepare(15.0, sampleRate);
    reset();
  }

  void reset() {
    for (auto &b : mBuf)
      std::fill(b.begin(), b.end(), 0.0f);
    std::fill(mMono.begin(), mMono.end(), 0.0f);
    for (auto &f : mAntiAlias)
      f.reset();
    mWrite = 0;
    mPhase = 0.0;
    mOffset[0] = mOffset[1] = kMinOffset;
    mWindow.snap();
    mRatio.snap();
    mEnable.snap();
  }

  /// `amountPct` 0..100 maps to -12..+12 semitones with 50 = no shift.
  /// `speedPct` shortens the grains: slow is smooth, fast tracks quick
  /// phrases better.
  void setParameters(float amountPct, float speedPct) {
    float semis = (clampTo(amountPct, 0.0f, 100.0f) - 50.0f) / 50.0f * 12.0f;
    if (std::fabs(semis) < 0.05f)
      semis = 0.0f;
    mSemitones = semis;
    mRatio.set(std::pow(2.0f, semis / 12.0f));
    const float ms = 80.0f - 0.62f * clampTo(speedPct, 0.0f, 100.0f);
    mWindow.set((float)(ms * 0.001 * mSampleRate));
    updateEngaged();
  }
  void setEnabled(bool on) {
    mEnabled = on;
    updateEngaged();
  }
  void snapParameters() {
    mWindow.snap();
    mRatio.snap();
    mEnable.snap();
  }
  float semitones() const { return mSemitones; }

  inline void process(float *x, int nch) {
    const float fade = mEnable.next();
    if (mEnable.idle())
      return;

    const float ratio = mRatio.next();
    const float window = mWindow.next();

    // Band-limit before shifting up, so the faster read-out cannot alias.
    const bool limit = ratio > 1.02f;
    if (limit && ratio != mAntiAliasRatio) {
      mAntiAliasRatio = ratio;
      for (auto &f : mAntiAlias)
        f.set(SVF::LowPass, 0.45 * mSampleRate / ratio, 0.707, mSampleRate);
    }
    float mono = 0.0f;
    for (int c = 0; c < nch; ++c) {
      float in = x[c];
      const float lp = (float)mAntiAlias[c].process((double)in);
      if (limit)
        in = lp;
      mBuf[c][(size_t)mWrite] = in;
      mono += in;
    }
    mMono[(size_t)mWrite] = mono / (float)nch;

    const double phase[2] = {mPhase, mPhase + 0.5 >= 1.0 ? mPhase - 0.5
                                                        : mPhase + 0.5};
    float wet[kMaxChannels] = {0.0f, 0.0f};
    for (int t = 0; t < 2; ++t) {
      const float s = std::sin((float)(kPi * phase[t]));
      const float gain = s * s;
      const double delay = phase[t] * window + mOffset[t];
      for (int c = 0; c < nch; ++c)
        wet[c] += gain * read(mBuf[c], delay);
    }
    for (int c = 0; c < nch; ++c)
      x[c] += fade * (wet[c] - x[c]);

    // Shifting up reads faster than we write, so the delay shrinks.
    const double before = mPhase;
    mPhase += (1.0 - (double)ratio) / (double)window;
    if (mPhase >= 1.0) {
      mPhase -= 1.0;
      splice(0, 1, 0.0, window);
    } else if (mPhase < 0.0) {
      mPhase += 1.0;
      splice(0, 1, 1.0, window);
    } else if (before < 0.5 && mPhase >= 0.5) {
      splice(1, 0, 0.0, window);
    } else if (before >= 0.5 && mPhase < 0.5) {
      splice(1, 0, 1.0, window);
    }
    mWrite = (mWrite + 1) & mMask;
  }

private:
  static constexpr int kMinOffset = 4;

  void updateEngaged() { mEnable.set(mEnabled && mSemitones != 0.0f); }

  inline float read(const std::vector<float> &buf, double delay) const {
    const double pos = (double)mWrite - delay;
    const double fl = std::floor(pos);
    const float f = (float)(pos - fl);
    const int i = (int)fl;
    const float y0 = buf[(size_t)((i - 1) & mMask)];
    const float y1 = buf[(size_t)(i & mMask)];
    const float y2 = buf[(size_t)((i + 1) & mMask)];
    const float y3 = buf[(size_t)((i + 2) & mMask)];
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
  }

  /// Tap `t` has just faded to silence and restarts at `newPhase`. Pick the
  /// offset (up to one pitch period) that best lines its waveform up with the
  /// tap that is currently audible.
  void splice(int t, int other, double newPhase, float window) {
    const double otherPhase =
        (t == 1) ? mPhase : (mPhase >= 0.5 ? mPhase - 0.5 : mPhase + 0.5);
    const int ref = mWrite - (int)(otherPhase * window + mOffset[other]);
    const int base = mWrite - (int)(newPhase * window);

    auto difference = [&](int k, int stride) {
      float acc = 0.0f;
      for (int n = 0; n < mCompare; n += stride)
        acc += std::fabs(mMono[(size_t)((ref - n) & mMask)] -
                         mMono[(size_t)((base - k - n) & mMask)]);
      return acc;
    };

    int best = kMinOffset;
    float bestScore = 1.0e30f;
    for (int k = kMinOffset; k <= kMinOffset + mMaxLag; k += 4) {
      const float s = difference(k, 4);
      if (s < bestScore) {
        bestScore = s;
        best = k;
      }
    }
    bestScore = 1.0e30f;
    int fine = best;
    for (int k = std::max((int)kMinOffset, best - 3); k <= best + 3; ++k) {
      const float s = difference(k, 2);
      if (s < bestScore) {
        bestScore = s;
        fine = k;
      }
    }
    mOffset[t] = (double)fine;
  }

  double mSampleRate = 44100.0;
  std::vector<float> mBuf[kMaxChannels], mMono;
  SVF mAntiAlias[kMaxChannels];
  Smoother mWindow, mRatio;
  Fade mEnable;
  int mSize = 0, mMask = 0, mWrite = 0, mMaxLag = 0, mCompare = 0;
  double mPhase = 0.0, mOffset[2] = {kMinOffset, kMinOffset};
  float mSemitones = 0.0f, mAntiAliasRatio = 0.0f;
  bool mEnabled = false;
};

// MARK: - De-esser

/// Dynamic-shelf de-esser. Only the top of the spectrum is turned down, and
/// only when it dominates the signal (an "s", not a bright vowel), so the
/// voice keeps its top end. With no sibilance present the output is the input,
/// bit for bit.
class DeEsser {
public:
  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    mAttack = timeCoef(0.4, sampleRate);
    mRelease = timeCoef(35.0, sampleRate);
    mFullRelease = timeCoef(35.0, sampleRate);
    mGrAttack = timeCoef(0.6, sampleRate);
    mGrRelease = timeCoef(25.0, sampleRate);
    mEnable.prepare(10.0, sampleRate);
    mFreq.prepare(30.0, sampleRate);
    reset();
  }

  void reset() {
    for (auto &f : mBand)
      f.reset();
    for (auto &f : mShelf)
      f.reset();
    mEnvHigh = mEnvFull = 0.0f;
    mReductionDb = 0.0f;
    mFreq.snap();
    mFreqApplied = -1.0f;
    mEnable.snap();
  }

  void setParameters(float thresholdDb, float frequency, float ratio,
                     float rangeDb) {
    mThresholdDb = thresholdDb;
    mFreq.set(clampTo(frequency, 1000.0f, 16000.0f));
    mSlope = 1.0f - 1.0f / std::max(1.0f, ratio);
    mRangeDb = std::max(0.0f, -rangeDb);
  }
  void setEnabled(bool on) { mEnable.set(on); }
  void snapParameters() {
    mFreq.snap();
    mEnable.snap();
  }

  /// Applied reduction of the sibilant band in dB (0 or negative).
  float reductionDb() const {
    return mEnable.idle() ? 0.0f : -mReductionDb * mEnable.value;
  }

  inline void process(float *x, int nch) {
    const float fade = mEnable.next();
    if (mEnable.idle())
      return;

    const float freq = mFreq.next();
    if (std::fabs(freq - mFreqApplied) > 0.5f) {
      mFreqApplied = freq;
      for (auto &f : mBand)
        f.set(SVF::HighPass, freq, 0.707, mSampleRate);
      // The cut is a shelf that starts a little below the detection band, so
      // it is already most of the way down at the Frequency setting.
      for (auto &f : mShelf)
        f.set(SVF::LowPass, 0.7 * freq, 0.707, mSampleRate);
    }

    double band[kMaxChannels], high[kMaxChannels];
    float peakHigh = 0.0f, peakFull = 0.0f;
    for (int c = 0; c < nch; ++c) {
      const float detect = (float)mBand[c].process((double)x[c]);
      double low;
      mShelf[c].processAll((double)x[c], low, band[c], high[c]);
      peakHigh = std::max(peakHigh, std::fabs(detect));
      peakFull = std::max(peakFull, std::fabs(x[c]));
    }
    mEnvHigh = peakHigh > mEnvHigh ? peakHigh + mAttack * (mEnvHigh - peakHigh)
                                   : peakHigh + mRelease * (mEnvHigh - peakHigh);
    mEnvFull = peakFull > mEnvFull ? peakFull + mAttack * (mEnvFull - peakFull)
                                   : peakFull + mFullRelease * (mEnvFull - peakFull);

    float wanted = 0.0f;
    if (mEnvHigh > 1.0e-5f) {
      const float over = linToDb(mEnvHigh) - mThresholdDb;
      const float knee = 6.0f;
      float gr = 0.0f;
      if (over > 0.5f * knee)
        gr = over * mSlope;
      else if (over > -0.5f * knee)
        gr = mSlope * (over + 0.5f * knee) * (over + 0.5f * knee) / (2.0f * knee);
      // How much of the signal is "s"? 0 for a vowel, 1 for pure sibilance.
      const float share = mEnvHigh / (mEnvFull + 1.0e-9f);
      const float t = clampTo((share - 0.12f) / 0.30f, 0.0f, 1.0f);
      wanted = std::min(gr * t * t * (3.0f - 2.0f * t), mRangeDb);
    }
    const float c = wanted > mReductionDb ? mGrAttack : mGrRelease;
    mReductionDb = wanted + c * (mReductionDb - wanted);
    if (mReductionDb < 1.0e-4f && wanted == 0.0f)
      mReductionDb = 0.0f;

    if (mReductionDb > 0.0f) {
      // Second-order high shelf with gain g, written as a correction to the
      // input: x = low + band + high  ->  y = low + sqrt(g) band + g high.
      const float g = dbToLin(-mReductionDb * fade);
      const float sg = std::sqrt(g);
      for (int c2 = 0; c2 < nch; ++c2)
        x[c2] += (float)((sg - 1.0f) * band[c2] + (g - 1.0f) * high[c2]);
    }
  }

private:
  double mSampleRate = 44100.0;
  SVF mBand[kMaxChannels], mShelf[kMaxChannels];
  Smoother mFreq;
  Fade mEnable;
  float mFreqApplied = -1.0f;
  float mThresholdDb = -20.0f, mSlope = 0.8f, mRangeDb = 6.0f;
  float mAttack = 0.0f, mRelease = 0.0f, mFullRelease = 0.0f;
  float mGrAttack = 0.0f, mGrRelease = 0.0f;
  float mEnvHigh = 0.0f, mEnvFull = 0.0f, mReductionDb = 0.0f;
};

// MARK: - Spectral balance (the "smart" supervisor's ears)

/// Compares the energy in one band against the 500 Hz - 2 kHz "core" of the
/// voice and turns the excess into a correction amount in dB. Two of these
/// drive the automatic behaviour of the chain:
///   * low mids (200-500 Hz) too strong after the EQ  -> dip the mud band
///   * 2-5 kHz too strong after the saturator         -> back the drive off
/// The bands have 24 dB/octave edges so a strong neighbour does not leak into
/// the measurement.
class SpectralBalance {
public:
  void prepare(double sampleRate, double bandLow, double bandHigh,
               double thresholdDb, double slope, double maxDb, double attackMs,
               double releaseMs) {
    mBand.set(bandLow, bandHigh, sampleRate);
    mCore.set(500.0, 2000.0, sampleRate);
    mMeanCoef = timeCoef(60.0, sampleRate);
    const double blockRate = sampleRate / kBlock;
    mAttack = timeCoef(attackMs, blockRate);
    mRelease = timeCoef(releaseMs, blockRate);
    mThresholdDb = (float)thresholdDb;
    mSlope = (float)slope;
    mMaxDb = (float)maxDb;
    reset();
  }

  void reset() {
    mBand.reset();
    mCore.reset();
    mBandMs = mCoreMs = 0.0f;
    mAmountDb = 0.0f;
    mCounter = 0;
  }

  /// Correction amount in dB, 0...maxDb.
  float amountDb() const { return mAmountDb; }

  inline void analyse(float mono, bool enabled) {
    const float b = (float)mBand.process((double)mono);
    const float k = (float)mCore.process((double)mono);
    mBandMs = b * b + mMeanCoef * (mBandMs - b * b);
    mCoreMs = k * k + mMeanCoef * (mCoreMs - k * k);
    if (++mCounter < kBlock)
      return;
    mCounter = 0;
    float wanted = 0.0f;
    // Only judge the balance while there is a voice to judge (> -50 dBFS).
    if (enabled && mBandMs + mCoreMs > 1.0e-5f) {
      const float ratioDb = 0.5f * (linToDb(mBandMs + 1.0e-12f) -
                                    linToDb(mCoreMs + 1.0e-12f));
      wanted = clampTo((ratioDb - mThresholdDb) * mSlope, 0.0f, mMaxDb);
    }
    const float c = wanted > mAmountDb ? mAttack : mRelease;
    mAmountDb = wanted + c * (mAmountDb - wanted);
    if (mAmountDb < 1.0e-3f)
      mAmountDb = 0.0f;
  }

private:
  /// Fourth-order high-pass into fourth-order low-pass.
  struct BandFilter {
    SVF hp[2], lp[2];
    void set(double low, double high, double sampleRate) {
      for (auto &f : hp)
        f.set(SVF::HighPass, low, 0.7071, sampleRate);
      for (auto &f : lp)
        f.set(SVF::LowPass, high, 0.7071, sampleRate);
    }
    void reset() {
      for (auto &f : hp)
        f.reset();
      for (auto &f : lp)
        f.reset();
    }
    inline double process(double x) {
      return lp[1].process(lp[0].process(hp[1].process(hp[0].process(x))));
    }
  };

  static constexpr int kBlock = 16;
  BandFilter mBand, mCore;
  float mMeanCoef = 0.0f, mAttack = 0.0f, mRelease = 0.0f;
  float mThresholdDb = 0.0f, mSlope = 0.5f, mMaxDb = 6.0f;
  float mBandMs = 0.0f, mCoreMs = 0.0f, mAmountDb = 0.0f;
  int mCounter = 0;
};

// MARK: - Equaliser

struct EQSettings {
  float lowCutFreq = 80.0f;
  float lowFreq = 120.0f, lowGain = 0.0f, lowQ = 0.707f;
  float midFreq = 1000.0f, midGain = 0.0f, midQ = 0.707f;
  float highFreq = 8000.0f, highGain = 0.0f, highQ = 0.707f;
  float highCutFreq = 20000.0f, highCutResonanceDb = 0.0f;

  static constexpr float kHighCutOpen = 19900.0f;
  bool highCutActive() const { return highCutFreq < kHighCutOpen; }
  double highCutQ() const {
    return 0.7071 * std::pow(10.0, clampTo(highCutResonanceDb, -20.0f, 20.0f) / 20.0);
  }

  /// Magnitude of the whole EQ (without the automatic mud cut) in dB.
  double magnitudeDb(double freq, double sampleRate) const {
    double m = SVF::magnitude(SVF::HighPass, lowCutFreq, 0.7071, freq, sampleRate);
    m *= eqdesign::design(eqdesign::LowShelf, lowFreq, lowQ, lowGain, sampleRate)
             .magnitude(freq, sampleRate);
    m *= eqdesign::design(eqdesign::Bell, midFreq, midQ, midGain, sampleRate)
             .magnitude(freq, sampleRate);
    m *= eqdesign::design(eqdesign::HighShelf, highFreq, highQ, highGain, sampleRate)
             .magnitude(freq, sampleRate);
    if (highCutActive())
      m *= SVF::magnitude(SVF::LowPass, highCutFreq, highCutQ(), freq, sampleRate);
    return 20.0 * std::log10(std::max(m, 1.0e-9));
  }
};

/// Low cut, low shelf, mid bell, high shelf and high cut, plus one automatic
/// band: a bell at 320 Hz that is dipped while the low mids pile up (see
/// SpectralBalance) and released again when the voice moves up.
class Equalizer {
public:
  static constexpr int kControlInterval = 16;

  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    mSmooth = timeCoef(25.0, sampleRate / kControlInterval);
    mEnable.prepare(10.0, sampleRate);
    // Low mids against the core of the voice: starts dipping when the
    // 200-500 Hz band is more than 4 dB hotter, 0.6 dB per dB, 5 dB at most.
    mBalance.prepare(sampleRate, 200.0, 500.0, 4.0, 0.6, 5.0, 150.0, 600.0);
    reset();
  }

  void reset() {
    for (int c = 0; c < kMaxChannels; ++c) {
      mLowCut[c].reset();
      mLow[c].reset();
      mMid[c].reset();
      mHigh[c].reset();
      mHighCut[c].reset();
      mMud[c].reset();
    }
    mBalance.reset();
    mCurrent = mTarget;
    mMudDb = 0.0f;
    mCounter = 0;
    mEnable.snap();
    redesign();
  }

  void setSettings(const EQSettings &s) { mTarget = s; }
  void setEnabled(bool on) { mEnable.set(on); }
  void setSmart(bool on) { mSmart = on; }
  void snapParameters() {
    mEnable.snap();
    mCurrent = mTarget;
    redesign();
  }
  /// Depth of the automatic mud cut in dB (0 or negative).
  float mudCutDb() const { return mEnable.idle() ? 0.0f : -mMudDb; }

  inline void process(float *x, int nch) {
    const float fade = mEnable.next();
    if (mEnable.idle())
      return;
    if (--mCounter <= 0) {
      mCounter = kControlInterval;
      glide();
    }
    double s[kMaxChannels];
    float mono = 0.0f;
    for (int c = 0; c < nch; ++c) {
      double v = mLowCut[c].process((double)x[c]);
      v = mLow[c].process(v);
      v = mMid[c].process(v);
      v = mHigh[c].process(v);
      const double lp = mHighCut[c].process(v);
      if (mCurrent.highCutActive())
        v = lp;
      s[c] = v;
      mono += (float)v;
    }
    // The supervisor listens after the user's EQ, before the automatic band.
    mBalance.analyse(mono / (float)nch, mSmart);
    for (int c = 0; c < nch; ++c) {
      const float wet = (float)mMud[c].process(s[c]);
      x[c] += fade * (wet - x[c]);
    }
  }

private:
  static inline bool glideValue(float &v, float target, float coef, bool logScale) {
    if (v == target)
      return false;
    if (logScale) {
      const float lv = std::log(v), lt = std::log(target);
      float n = lt + coef * (lv - lt);
      if (std::fabs(n - lt) < 1.0e-4f) {
        v = target;
      } else {
        v = std::exp(n);
      }
    } else {
      v = target + coef * (v - target);
      if (std::fabs(v - target) < 1.0e-3f)
        v = target;
    }
    return true;
  }

  void glide() {
    bool changed = false;
    changed |= glideValue(mCurrent.lowCutFreq, mTarget.lowCutFreq, mSmooth, true);
    changed |= glideValue(mCurrent.lowFreq, mTarget.lowFreq, mSmooth, true);
    changed |= glideValue(mCurrent.lowGain, mTarget.lowGain, mSmooth, false);
    changed |= glideValue(mCurrent.lowQ, mTarget.lowQ, mSmooth, true);
    changed |= glideValue(mCurrent.midFreq, mTarget.midFreq, mSmooth, true);
    changed |= glideValue(mCurrent.midGain, mTarget.midGain, mSmooth, false);
    changed |= glideValue(mCurrent.midQ, mTarget.midQ, mSmooth, true);
    changed |= glideValue(mCurrent.highFreq, mTarget.highFreq, mSmooth, true);
    changed |= glideValue(mCurrent.highGain, mTarget.highGain, mSmooth, false);
    changed |= glideValue(mCurrent.highQ, mTarget.highQ, mSmooth, true);
    changed |= glideValue(mCurrent.highCutFreq, mTarget.highCutFreq, mSmooth, true);
    changed |= glideValue(mCurrent.highCutResonanceDb,
                          mTarget.highCutResonanceDb, mSmooth, false);
    const float mud = mBalance.amountDb();
    const bool mudChanged = std::fabs(mud - mMudDb) > 0.02f || (mud == 0.0f && mMudDb != 0.0f);
    if (mudChanged)
      mMudDb = mud;
    if (changed || mudChanged)
      redesign();
  }

  void redesign() {
    const double fs = mSampleRate;
    const BiquadCoefs low = eqdesign::design(eqdesign::LowShelf, mCurrent.lowFreq,
                                             mCurrent.lowQ, mCurrent.lowGain, fs);
    const BiquadCoefs mid = eqdesign::design(eqdesign::Bell, mCurrent.midFreq,
                                             mCurrent.midQ, mCurrent.midGain, fs);
    const BiquadCoefs high = eqdesign::design(
        eqdesign::HighShelf, mCurrent.highFreq, mCurrent.highQ, mCurrent.highGain, fs);
    const BiquadCoefs mud = eqdesign::design(eqdesign::Bell, 320.0, 1.1, -mMudDb, fs);
    for (int c = 0; c < kMaxChannels; ++c) {
      mLowCut[c].set(SVF::HighPass, mCurrent.lowCutFreq, 0.7071, fs);
      mLow[c].coefs = low;
      mMid[c].coefs = mid;
      mHigh[c].coefs = high;
      mHighCut[c].set(SVF::LowPass, std::min(mCurrent.highCutFreq, 20000.0f),
                      mCurrent.highCutQ(), fs);
      mMud[c].coefs = mud;
    }
  }

  double mSampleRate = 44100.0;
  EQSettings mTarget, mCurrent;
  SVF mLowCut[kMaxChannels], mHighCut[kMaxChannels];
  Biquad mLow[kMaxChannels], mMid[kMaxChannels], mHigh[kMaxChannels],
      mMud[kMaxChannels];
  SpectralBalance mBalance;
  Fade mEnable;
  float mSmooth = 0.0f, mMudDb = 0.0f;
  int mCounter = 0;
  bool mSmart = true;
};

// MARK: - FET compressor

/// FET-style compressor: a fixed threshold that you drive into with the Input
/// knob, a knee that hardens as the ratio goes up, and a two-stage release
/// (the first half of the gain reduction recovers at the Release time, the
/// rest lets go more slowly) so it can work hard without pumping.
class FETCompressor {
public:
  static constexpr float kThresholdDb = -20.0f;

  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    // Sidechain high-pass: keeps plosives and proximity boom from pumping.
    mScCoef = (float)(1.0 - std::exp(-2.0 * kPi * 60.0 / sampleRate));
    mSlowAttack = timeCoef(350.0, sampleRate);
    mInput.prepare(20.0, sampleRate);
    mMakeup.prepare(20.0, sampleRate);
    mEnable.prepare(10.0, sampleRate);
    reset();
  }

  void reset() {
    mScState[0] = mScState[1] = 0.0f;
    mEnv = mSlow = 0.0f;
    mInput.snap();
    mMakeup.snap();
    mEnable.snap();
  }

  void setParameters(float inputDb, float ratio, float attackMs,
                     float releaseMs, float makeupDb, bool autoMakeup) {
    mRatio = clampTo(ratio, 1.0f, 20.0f);
    mSlope = 1.0f - 1.0f / mRatio;
    mKnee = 2.0f + 16.0f / mRatio;
    mAttack = timeCoef(std::max(0.02f, attackMs), mSampleRate);
    mRelease = timeCoef(std::max(5.0f, releaseMs), mSampleRate);
    mSlowRelease = timeCoef(std::max(5.0f, releaseMs) * 4.0, mSampleRate);
    mInput.set(dbToLin(inputDb));
    float makeup = makeupDb;
    if (autoMakeup) {
      // Undo the drive and give back the reduction a -10 dBFS phrase gets, so
      // Input becomes "how much compression" at a steady loudness.
      makeup = -inputDb + staticReduction(-10.0f + inputDb);
    }
    mMakeup.set(dbToLin(makeup));
  }
  void setEnabled(bool on) { mEnable.set(on); }
  void snapParameters() {
    mInput.snap();
    mMakeup.snap();
    mEnable.snap();
  }

  /// Gain reduction in dB (0 or negative).
  float reductionDb() const {
    return mEnable.idle() ? 0.0f : -std::max(mEnv, 0.5f * mSlow) * mEnable.value;
  }

  /// Positive reduction in dB for a (driven) level in dBFS.
  float staticReduction(float levelDb) const {
    const float over = levelDb - kThresholdDb;
    if (over <= -0.5f * mKnee)
      return 0.0f;
    if (over < 0.5f * mKnee)
      return mSlope * (over + 0.5f * mKnee) * (over + 0.5f * mKnee) / (2.0f * mKnee);
    return mSlope * over;
  }

  inline void process(float *x, int nch) {
    const float fade = mEnable.next();
    if (mEnable.idle())
      return;

    const float in = mInput.next();
    float level = 0.0f;
    for (int c = 0; c < nch; ++c) {
      const float driven = x[c] * in;
      mScState[c] += mScCoef * (driven - mScState[c]);
      level = std::max(level, std::fabs(driven - mScState[c]));
    }

    const float wanted = level > 1.0e-5f ? staticReduction(linToDb(level)) : 0.0f;
    mEnv = wanted > mEnv ? wanted + mAttack * (mEnv - wanted)
                         : wanted + mRelease * (mEnv - wanted);
    mSlow = mEnv > mSlow ? mEnv + mSlowAttack * (mSlow - mEnv)
                         : mEnv + mSlowRelease * (mSlow - mEnv);
    const float reduction = std::max(mEnv, 0.5f * mSlow);

    const float gain = in * mMakeup.next() *
                       (reduction > 1.0e-4f ? dbToLin(-reduction) : 1.0f);
    const float g = 1.0f + fade * (gain - 1.0f);
    for (int c = 0; c < nch; ++c)
      x[c] *= g;
  }

private:
  double mSampleRate = 44100.0;
  Smoother mInput, mMakeup;
  Fade mEnable;
  float mRatio = 4.0f, mSlope = 0.75f, mKnee = 6.0f;
  float mAttack = 0.0f, mRelease = 0.0f, mSlowAttack = 0.0f, mSlowRelease = 0.0f;
  float mScCoef = 0.0f, mScState[kMaxChannels] = {0.0f, 0.0f};
  float mEnv = 0.0f, mSlow = 0.0f;
};

// MARK: - Saturator

/// 4x-oversampled saturation in two flavours.
///   Tape: a soft symmetric curve (odd harmonics) with the highs pushed into
///         the curve harder, so they compress first, the way tape does.
///   Tube: an asymmetric curve (even harmonics) with the highs kept out of
///         the curve, so the top end stays clear while the body thickens.
/// The emphasis filters before and after the curve are exact inverses, so at
/// low level the module is flat.
class Saturator {
public:
  static constexpr int kLatency = Oversampler4x::kLatency;
  enum Type { Tape = 0, Tube = 1 };

  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    for (int c = 0; c < kMaxChannels; ++c) {
      mOS[c].prepare();
      mDelay[c].prepare(kLatency);
    }
    mDrive.prepare(30.0, sampleRate);
    mDamping.prepare(4.0, sampleRate);
    mEnable.prepare(10.0, sampleRate);
    mDcCoef = (float)(1.0 - std::exp(-2.0 * kPi * 8.0 / sampleRate));
    // 2-5 kHz against the core of the voice: starts easing the drive when the
    // band comes within 4 dB of the core, up to 6 dB less drive on an "s".
    mBalance.prepare(sampleRate, 2000.0, 5000.0, -4.0, 0.75, 6.0, 4.0, 90.0);
    mTrim[Tape].build(kMaxDriveDb, [](float v) { return tapeCurve(v); });
    mTrim[Tube].build(kMaxDriveDb, [](float v) { return tubeCurve(v); });
    applyType(mType);
    reset();
  }

  void reset() {
    for (int c = 0; c < kMaxChannels; ++c) {
      mOS[c].reset();
      mDelay[c].reset();
      mPre[c] = mPost[c] = Shelf1();
      mDc[c] = 0.0f;
    }
    applyType(mType);
    mBalance.reset();
    mDrive.snap();
    mDamping.snap(0.0f);
    mEnable.snap();
  }

  void setParameters(float drivePct, int type) {
    mDrive.set(kMaxDriveDb * clampTo(drivePct * 0.01f, 0.0f, 1.0f));
    mWantedType = type >= 1 ? Tube : Tape;
    updateEngaged();
  }
  void setEnabled(bool on) {
    mEnabled = on;
    updateEngaged();
  }
  void setSmart(bool on) { mSmart = on; }
  void snapParameters() {
    mDrive.snap();
    if (mWantedType != mType)
      applyType(mWantedType);
    updateEngaged();
    mEnable.snap();
  }

  /// How far the supervisor is currently holding the drive back, in dB.
  float dampingDb() const { return mEnable.idle() ? 0.0f : -mBalance.amountDb(); }

  inline void process(float *x, int nch) {
    if (mEnable.idle()) {
      // Silent while faded out: this is the moment to swap the curve.
      if (mWantedType != mType) {
        applyType(mWantedType);
        updateEngaged();
      }
      for (int c = 0; c < nch; ++c)
        x[c] = mDelay[c].process(x[c], kLatency);
      mWarmup = kWarmupSamples;
      return;
    }
    // Coming back on: the oversampling filters have not seen audio while the
    // module was off. Run them unheard until they are primed, then fade in.
    float fade = 0.0f;
    if (mWarmup > 0)
      --mWarmup;
    else
      fade = mEnable.next();

    mDamping.set(mSmart ? mBalance.amountDb() : 0.0f);
    const float driveDb = std::max(0.0f, mDrive.next() - mDamping.next());
    const float drive = dbToLin(driveDb);
    const Type type = mType;
    const float trim = mTrim[type].at(driveDb);

    float mono = 0.0f;
    for (int c = 0; c < nch; ++c) {
      const float dry = mDelay[c].process(x[c], kLatency);
      Shelf1 &pre = mPre[c];
      Shelf1 &post = mPost[c];
      float wet = mOS[c].process(x[c], [&](float v) {
        const float u = drive * pre.process(v);
        const float y = type == Tape ? tapeCurve(u) : tubeCurve(u);
        return post.process(y * trim);
      });
      // The asymmetric curve produces a level-dependent DC offset.
      mDc[c] += mDcCoef * (wet - mDc[c]);
      wet -= mDc[c];
      mono += wet;
      x[c] = dry + fade * (wet - dry);
    }
    mBalance.analyse(mono / (float)nch, mSmart);
  }

private:
  /// First-order shelf at the oversampled rate; `inverse()` undoes it exactly.
  struct Shelf1 {
    float b0 = 1.0f, b1 = 0.0f, a1 = 0.0f, z = 0.0f;
    void design(double freq, double gainDb, double sampleRate) {
      const double g = std::pow(10.0, gainDb / 20.0), sg = std::sqrt(g);
      const double k = std::tan(kPi * freq / sampleRate);
      const double a0 = 1.0 / sg + k;
      b0 = (float)((sg + k) / a0);
      b1 = (float)((k - sg) / a0);
      a1 = (float)((k - 1.0 / sg) / a0);
    }
    Shelf1 inverse() const {
      Shelf1 s;
      s.b0 = 1.0f / b0;
      s.b1 = a1 / b0;
      s.a1 = b1 / b0;
      return s;
    }
    inline float process(float x) {
      const float y = b0 * x + z;
      z = b1 * x - a1 * y;
      return y;
    }
  };

  static constexpr float kMaxDriveDb = 24.0f;
  static constexpr int kWarmupSamples = 4 * Oversampler4x::kLatency;
  int mWarmup = 0;
  static constexpr float kBias = 0.35f;
  static constexpr float kBiasTanh = 0.336375544f;        // tanh(0.35)
  static constexpr float kBiasNorm = 1.0f / 0.886851493f; // 1 / (1 - tanh^2)

  /// Soft, symmetric: odd harmonics with a slow approach to the ceiling.
  static inline float tapeCurve(float u) { return u / std::sqrt(1.0f + u * u); }
  /// Biased tanh: the two half-waves clip differently -> even harmonics.
  static inline float tubeCurve(float u) {
    return (std::tanh(u + kBias) - kBiasTanh) * kBiasNorm;
  }

  void updateEngaged() {
    // Fade out, swap the curve while silent, fade back in.
    mEnable.set(mEnabled && mWantedType == mType);
  }

  void applyType(Type type) {
    mType = type;
    Shelf1 pre;
    pre.design(3500.0, type == Tape ? 4.0 : -6.0, mSampleRate * 4.0);
    const Shelf1 post = pre.inverse();
    for (int c = 0; c < kMaxChannels; ++c) {
      mPre[c] = pre;
      mPost[c] = post;
    }
  }

  double mSampleRate = 44100.0;
  Oversampler4x mOS[kMaxChannels];
  FixedDelay mDelay[kMaxChannels];
  Shelf1 mPre[kMaxChannels], mPost[kMaxChannels];
  SpectralBalance mBalance;
  LoudnessTrim mTrim[2];
  Smoother mDrive, mDamping;
  Fade mEnable;
  Type mType = Tape, mWantedType = Tape;
  bool mEnabled = false, mSmart = true;
  float mDcCoef = 0.0f, mDc[kMaxChannels] = {0.0f, 0.0f};
};

// MARK: - Delay

/// Echo with a filtered feedback path: every repeat loses a little low end
/// and a little top, so the echoes sit behind the voice instead of stacking
/// up on it. Changing the time glides like a tape machine rather than
/// clicking.
class EchoDelay {
public:
  static constexpr double kMaxSeconds = 2.0;

  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    mSize = nextPow2((int)(sampleRate * (kMaxSeconds + 0.05)) + 8);
    mMask = mSize - 1;
    for (auto &b : mBuf)
      b.assign((size_t)mSize, 0.0f);
    mTime.prepare(120.0, sampleRate);
    mFeedback.prepare(30.0, sampleRate);
    mMix.prepare(30.0, sampleRate);
    mEnable.prepare(15.0, sampleRate);
    mHpCoef = (float)(1.0 - std::exp(-2.0 * kPi * 120.0 / sampleRate));
    mLpCoef = (float)(1.0 - std::exp(-2.0 * kPi * 6500.0 / sampleRate));
    reset();
  }

  void reset() {
    clear();
    mTime.snap();
    mFeedback.snap();
    mMix.snap();
    mEnable.snap();
  }

  void setParameters(float seconds, float feedbackPct, float mixPct) {
    const float s = clampTo(seconds, 0.001f, (float)kMaxSeconds);
    mTime.set((float)(s * mSampleRate));
    mFeedback.set(clampTo(feedbackPct * 0.01f, 0.0f, 0.95f));
    mMix.set(clampTo(mixPct * 0.01f, 0.0f, 1.0f));
  }
  void setEnabled(bool on) { mEnable.set(on); }
  void snapParameters() {
    mTime.snap();
    mFeedback.snap();
    mMix.snap();
    mEnable.snap();
  }

  inline void process(float *x, int nch) {
    const float fade = mEnable.next();
    if (mEnable.idle()) {
      if (!mCleared)
        clear();
      return;
    }
    mCleared = false;

    const float delay = mTime.next();
    const float feedback = mFeedback.next();
    float dryGain, wetGain;
    mixGains(mMix.next(), dryGain, wetGain);

    const double pos = (double)mWrite - (double)delay;
    const double fl = std::floor(pos);
    const float f = (float)(pos - fl);
    const int i = (int)fl;
    // Third-order Lagrange coefficients for the fractional read position.
    const float c0 = -f * (f - 1.0f) * (f - 2.0f) / 6.0f;
    const float c1 = (f + 1.0f) * (f - 1.0f) * (f - 2.0f) / 2.0f;
    const float c2 = -(f + 1.0f) * f * (f - 2.0f) / 2.0f;
    const float c3 = (f + 1.0f) * f * (f - 1.0f) / 6.0f;

    for (int c = 0; c < nch; ++c) {
      const std::vector<float> &b = mBuf[c];
      const float echo = c0 * b[(size_t)((i - 1) & mMask)] +
                         c1 * b[(size_t)(i & mMask)] +
                         c2 * b[(size_t)((i + 1) & mMask)] +
                         c3 * b[(size_t)((i + 2) & mMask)];
      // Tone of the repeats.
      mHp[c] += mHpCoef * (echo - mHp[c]);
      mLp[c] += mLpCoef * ((echo - mHp[c]) - mLp[c]);
      // The line is fed through the enable fade so the first echo after
      // switching on starts as smoothly as the switch itself.
      float back = fade * x[c] + feedback * mLp[c];
      // Transparent below full scale, rounds off above it.
      const float mag = std::fabs(back);
      if (mag > 1.0f)
        back = std::copysign(1.0f + std::tanh(mag - 1.0f), back);
      mBuf[c][(size_t)mWrite] = back;
      const float wet = dryGain * x[c] + wetGain * echo;
      x[c] += fade * (wet - x[c]);
    }
    mWrite = (mWrite + 1) & mMask;
  }

private:
  void clear() {
    for (auto &b : mBuf)
      std::fill(b.begin(), b.end(), 0.0f);
    mHp[0] = mHp[1] = mLp[0] = mLp[1] = 0.0f;
    mCleared = true;
  }

  double mSampleRate = 44100.0;
  std::vector<float> mBuf[kMaxChannels];
  Smoother mTime, mFeedback, mMix;
  Fade mEnable;
  int mSize = 0, mMask = 0, mWrite = 0;
  float mHpCoef = 0.0f, mLpCoef = 0.0f;
  float mHp[kMaxChannels] = {0.0f, 0.0f}, mLp[kMaxChannels] = {0.0f, 0.0f};
  bool mCleared = true;
};

// MARK: - Reverb

/// Stereo feedback-delay-network reverb: eight delay lines mixed through a
/// Hadamard matrix. The decay time is set exactly (per-line gains computed
/// from the wanted RT60), highs decay faster than lows (Damp), four of the
/// lines are gently modulated to break up metallic ringing, and the input is
/// pre-delayed, high-passed and diffused so the tail starts dense and stays
/// out of the way of the dry voice.
class FDNReverb {
public:
  static constexpr int kLines = 8;

  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    const double scale = sampleRate / 44100.0;
    static const int base[kLines] = {1117, 1361, 1613, 1933,
                                     2273, 2663, 3167, 3943};
    for (int i = 0; i < kLines; ++i) {
      mBase[i] = base[i] * scale;
      const int size = nextPow2((int)(mBase[i] * 1.5) + 64);
      mLine[i].assign((size_t)size, 0.0f);
      mLineMask[i] = size - 1;
      mLfoInc[i] = (float)(2.0 * kPi * (0.31 + 0.17 * i) / sampleRate);
    }
    static const double apMs[kDiffusers] = {4.77, 3.59, 12.73, 9.31};
    for (int i = 0; i < kDiffusers; ++i) {
      mApLen[i] = (int)(apMs[i] * 0.001 * sampleRate);
      const int size = nextPow2(mApLen[i] + 2);
      mAp[i].assign((size_t)size, 0.0f);
      mApMask[i] = size - 1;
    }
    const int preSize = nextPow2((int)(0.035 * sampleRate) + 2);
    mPre.assign((size_t)preSize, 0.0f);
    mPreMask = preSize - 1;
    mInputHpCoef = (float)(1.0 - std::exp(-2.0 * kPi * 150.0 / sampleRate));
    mModDepth = (float)(0.00012 * sampleRate);
    mSizeSmooth.prepare(250.0, sampleRate);
    mMix.prepare(30.0, sampleRate);
    mEnable.prepare(15.0, sampleRate);
    reset();
  }

  void reset() {
    clear();
    mSizeSmooth.snap();
    mMix.snap();
    mEnable.snap();
    updateDecay();
  }

  /// Size sets both the room dimensions and the decay time (0.3 s ... 6 s).
  void setParameters(float sizePct, float dampPct, float mixPct) {
    const float s = clampTo(sizePct * 0.01f, 0.0f, 1.0f);
    mSizeSmooth.set(0.5f + s);
    mRt60 = 0.3f * std::pow(20.0f, s);
    mHfRatio = 1.0f - 0.85f * clampTo(dampPct * 0.01f, 0.0f, 1.0f);
    mPreDelay = (int)((0.005 + 0.02 * s) * mSampleRate);
    mMix.set(clampTo(mixPct * 0.01f, 0.0f, 1.0f));
    updateDecay();
  }
  void setEnabled(bool on) { mEnable.set(on); }
  void snapParameters() {
    mSizeSmooth.snap();
    mMix.snap();
    mEnable.snap();
    updateDecay();
  }
  float decaySeconds() const { return mRt60; }

  inline void process(float *x, int nch) {
    const float fade = mEnable.next();
    if (mEnable.idle()) {
      if (!mCleared)
        clear();
      return;
    }
    mCleared = false;

    const float size = mSizeSmooth.next();
    if (!mSizeSmooth.settled() || size != mSizeApplied) {
      mSizeApplied = size;
      updateDecay();
    }
    float dryGain, wetGain;
    mixGains(mMix.next(), dryGain, wetGain);

    // Input: mono sum -> pre-delay -> high-pass -> diffusion.
    float in = nch == 2 ? 0.5f * (x[0] + x[1]) : x[0];
    mPre[(size_t)mPrePos] = in;
    in = mPre[(size_t)((mPrePos - mPreDelay) & mPreMask)];
    mPrePos = (mPrePos + 1) & mPreMask;
    mInputHp += mInputHpCoef * (in - mInputHp);
    in -= mInputHp;
    for (int i = 0; i < kDiffusers; ++i) {
      const float g = i < 2 ? 0.75f : 0.625f;
      const float delayed = mAp[i][(size_t)((mApPos[i] - mApLen[i]) & mApMask[i])];
      const float v = in + g * delayed;
      mAp[i][(size_t)mApPos[i]] = v;
      mApPos[i] = (mApPos[i] + 1) & mApMask[i];
      in = delayed - g * v;
    }

    // Read the lines.
    float out[kLines];
    for (int i = 0; i < kLines; ++i) {
      float delay = (float)mBase[i] * size;
      if (i & 1) {
        mLfoPhase[i] += mLfoInc[i];
        if (mLfoPhase[i] > 2.0f * (float)kPi)
          mLfoPhase[i] -= 2.0f * (float)kPi;
        delay += mModDepth * (1.0f + std::sin(mLfoPhase[i]));
      } else if (mSizeSmooth.settled()) {
        delay = std::floor(delay); // unmodulated lines stay lossless
      }
      const float pos = (float)mLinePos[i] - delay;
      const float fl = std::floor(pos);
      const float f = pos - fl;
      const int k = (int)fl;
      const std::vector<float> &b = mLine[i];
      out[i] = b[(size_t)(k & mLineMask[i])] * (1.0f - f) +
               b[(size_t)((k + 1) & mLineMask[i])] * f;
    }

    // Hadamard mix (fast Walsh-Hadamard transform), normalised to unit energy.
    float h[kLines];
    for (int i = 0; i < kLines; ++i)
      h[i] = out[i];
    for (int len = 1; len < kLines; len <<= 1)
      for (int i = 0; i < kLines; i += len << 1)
        for (int j = i; j < i + len; ++j) {
          const float a = h[j], b = h[j + len];
          h[j] = a + b;
          h[j + len] = a - b;
        }

    for (int i = 0; i < kLines; ++i) {
      // Decay gain and high-frequency damping in one one-pole filter.
      mDampState[i] = mDampGain[i] * h[i] * 0.35355339f +
                      mDampPole[i] * mDampState[i];
      const float inject = (i & 2) ? -in : in;
      mLine[i][(size_t)mLinePos[i]] = inject + mDampState[i];
      mLinePos[i] = (mLinePos[i] + 1) & mLineMask[i];
    }

    // Two decorrelated outputs from different sign patterns of the lines.
    const float left = out[0] - out[1] + out[2] - out[3] + out[4] - out[5] +
                       out[6] - out[7];
    const float right = out[0] + out[1] - out[2] - out[3] + out[4] + out[5] -
                        out[6] - out[7];
    const float level = mOutputGain;
    if (nch == 2) {
      const float l = dryGain * x[0] + wetGain * level * left;
      const float r = dryGain * x[1] + wetGain * level * right;
      x[0] += fade * (l - x[0]);
      x[1] += fade * (r - x[1]);
    } else {
      const float m = dryGain * x[0] + wetGain * level * 0.7071f * (left + right);
      x[0] += fade * (m - x[0]);
    }
  }

private:
  static constexpr int kDiffusers = 4;

  void clear() {
    for (auto &l : mLine)
      std::fill(l.begin(), l.end(), 0.0f);
    for (auto &a : mAp)
      std::fill(a.begin(), a.end(), 0.0f);
    std::fill(mPre.begin(), mPre.end(), 0.0f);
    std::fill(std::begin(mDampState), std::end(mDampState), 0.0f);
    mInputHp = 0.0f;
    mCleared = true;
  }

  void updateDecay() {
    const double size = mSizeSmooth.value > 0.0f ? mSizeSmooth.value : 1.0;
    double meanG2 = 0.0;
    for (int i = 0; i < kLines; ++i) {
      const double seconds = mBase[i] * size / mSampleRate;
      const double gDc = std::pow(10.0, -3.0 * seconds / mRt60);
      const double gHf = std::pow(10.0, -3.0 * seconds / (mRt60 * mHfRatio));
      const double r = gHf / gDc;
      const double pole = (1.0 - r) / (1.0 + r);
      mDampPole[i] = (float)pole;
      mDampGain[i] = (float)(gDc * (1.0 - pole));
      meanG2 += gDc * gDc / kLines;
    }
    // Longer decays store more energy; compensate so Size changes the length
    // of the tail, not how loud the reverb is.
    mOutputGain = (float)(kWetCalibration * std::sqrt(std::max(1.0e-6, 1.0 - meanG2)));
  }

  static constexpr double kWetCalibration = 0.30;

  double mSampleRate = 44100.0;
  double mBase[kLines] = {0};
  std::vector<float> mLine[kLines];
  int mLineMask[kLines] = {0}, mLinePos[kLines] = {0};
  float mLfoPhase[kLines] = {0}, mLfoInc[kLines] = {0};
  float mDampState[kLines] = {0}, mDampGain[kLines] = {0}, mDampPole[kLines] = {0};
  std::vector<float> mAp[kDiffusers];
  int mApLen[kDiffusers] = {0}, mApMask[kDiffusers] = {0}, mApPos[kDiffusers] = {0};
  std::vector<float> mPre;
  int mPreMask = 0, mPrePos = 0, mPreDelay = 0;
  Smoother mSizeSmooth, mMix;
  Fade mEnable;
  float mRt60 = 1.3f, mHfRatio = 0.6f, mSizeApplied = 0.0f;
  float mInputHp = 0.0f, mInputHpCoef = 0.0f, mModDepth = 0.0f;
  float mOutputGain = 0.3f;
  bool mCleared = true;
};

// MARK: - True-peak limiter

/// Look-ahead brickwall limiter with true-peak detection. The detector
/// reconstructs the waveform between samples (4x polyphase interpolation), so
/// peaks that only appear after D/A conversion are caught too. The gain is
/// shaped over the look-ahead window so it has always arrived before the peak
/// does: no overshoot, no clicks.
class TruePeakLimiter {
public:
  static constexpr int kDetectorDelay = 24;
  /// The gain is fully down this many samples before a peak and stays there
  /// as long after it, so the samples that shape an inter-sample peak all see
  /// the same gain.
  static constexpr int kGuard = 2;
  static constexpr double kMaxLookaheadMs = 5.0;

  void prepare(double sampleRate) {
    mSampleRate = sampleRate;
    mMaxLook = (int)(kMaxLookaheadMs * 0.001 * sampleRate) + 2;
    const int size = nextPow2(mMaxLook + kDetectorDelay + kGuard + 8);
    for (int c = 0; c < kMaxChannels; ++c) {
      mAudio[c].assign((size_t)size, 0.0f);
      mHist[c].fill(0.0f);
    }
    mAudioMask = size - 1;
    mQueueSize = nextPow2(mMaxLook + 2 * kGuard + 4);
    mQueueMask = mQueueSize - 1;
    mQueueVal.assign((size_t)mQueueSize, 1.0f);
    mQueuePos.assign((size_t)mQueueSize, 0);
    mBox.assign((size_t)mQueueSize, 1.0f);
    designInterpolator();
    mEnable.prepare(10.0, sampleRate);
    reset();
  }

  void reset() {
    for (int c = 0; c < kMaxChannels; ++c) {
      std::fill(mAudio[c].begin(), mAudio[c].end(), 0.0f);
      mHist[c].fill(0.0f);
    }
    std::fill(mBox.begin(), mBox.end(), 1.0f);
    mBoxSum = (double)mLook;
    mBoxPos = 0;
    mHead = mTail = 0;
    mTime = 0;
    mEnv = 1.0f;
    mGain = 1.0f;
    mEnable.snap();
  }

  void setParameters(float ceilingDb, float lookaheadMs, float releaseMs) {
    // A hair under the requested ceiling covers what the finite interpolator
    // cannot see.
    mCeiling = dbToLin(std::min(0.0f, ceilingDb) - 0.05f);
    mRelease = timeCoef(releaseMs, mSampleRate);
    const int look = clampTo((int)std::lround(lookaheadMs * 0.001 * mSampleRate),
                             1, mMaxLook - 2);
    if (look != mLook) {
      mLook = look;
      std::fill(mBox.begin(), mBox.end(), mEnv);
      mBoxSum = (double)mEnv * mLook;
      mHead = mTail = 0;
    }
  }
  void setEnabled(bool on) { mEnable.set(on); }
  void snapParameters() { mEnable.snap(); }

  /// Delay through the limiter in samples (also when it is switched off).
  int latency() const { return mLook - 1 + kDetectorDelay + kGuard; }
  /// Gain reduction in dB (0 or negative).
  float reductionDb() const {
    return mEnable.idle() ? 0.0f : linToDb(mGain) * mEnable.value;
  }

  inline void process(float *x, int nch) {
    const float fade = mEnable.next();
    const int delay = latency();
    if (mEnable.idle()) {
      for (int c = 0; c < nch; ++c) {
        mAudio[c][(size_t)mWrite] = x[c];
        x[c] = mAudio[c][(size_t)((mWrite - delay) & mAudioMask)];
      }
      mWrite = (mWrite + 1) & mAudioMask;
      mGain = 1.0f;
      return;
    }

    // 1. True peak of this frame across both channels.
    float peak = 0.0f;
    for (int c = 0; c < nch; ++c) {
      mAudio[c][(size_t)mWrite] = x[c];
      auto &h = mHist[c];
      h[(size_t)mHistPos] = x[c];
      for (int p = 0; p < kPhases; ++p) {
        float acc = 0.0f;
        const float *k = mInterp[(size_t)p].data();
        for (int t = 0; t < kTaps; ++t)
          acc += k[t] * h[(size_t)((mHistPos - t) & kHistMask)];
        peak = std::max(peak, std::fabs(acc));
      }
    }
    mHistPos = (mHistPos + 1) & kHistMask;

    // 2. Gain this peak needs, held for the look-ahead window (sliding min).
    const float needed = peak > mCeiling ? mCeiling / peak : 1.0f;
    while (mHead != mTail &&
           mQueueVal[(size_t)((mTail - 1) & mQueueMask)] >= needed)
      mTail = (mTail - 1) & mQueueMask;
    mQueueVal[(size_t)mTail] = needed;
    mQueuePos[(size_t)mTail] = mTime;
    mTail = (mTail + 1) & mQueueMask;
    while (mTime - mQueuePos[(size_t)mHead] > mLook + 2 * kGuard)
      mHead = (mHead + 1) & mQueueMask;
    const float held = mQueueVal[(size_t)mHead];
    ++mTime;

    // 3. Instant attack, exponential release.
    mEnv = held < mEnv ? held : 1.0f + mRelease * (mEnv - 1.0f);
    if (mEnv > 0.99999f && held >= 1.0f)
      mEnv = 1.0f;

    // 4. Average over the window: turns the step into a ramp that completes
    //    exactly when the peak leaves the delay line.
    mBoxSum += (double)mEnv - (double)mBox[(size_t)mBoxPos];
    mBox[(size_t)mBoxPos] = mEnv;
    mBoxPos = (mBoxPos + 1) % mLook;
    mGain = std::min(1.0f, (float)(mBoxSum / (double)mLook));

    const float g = 1.0f + fade * (mGain - 1.0f);
    for (int c = 0; c < nch; ++c)
      x[c] = g * mAudio[c][(size_t)((mWrite - delay) & mAudioMask)];
    mWrite = (mWrite + 1) & mAudioMask;
  }

private:
  static constexpr int kPhases = 4;
  static constexpr int kTaps = 48;
  static constexpr int kHistMask = 63;

  void designInterpolator() {
    // 193-tap Kaiser-windowed sinc, centred on tap 96 -> 24 samples of delay.
    // Long enough to stay accurate close to Nyquist, where the largest
    // inter-sample peaks come from.
    const int n = kPhases * kTaps + 1;
    const double centre = (n - 1) / 2.0, beta = 5.0;
    auto i0 = [](double v) {
      double sum = 1.0, term = 1.0;
      for (int k = 1; k < 40; ++k) {
        term *= (v / (2.0 * k)) * (v / (2.0 * k));
        sum += term;
      }
      return sum;
    };
    for (int p = 0; p < kPhases; ++p) {
      double sum = 0.0;
      for (int t = 0; t < kTaps; ++t) {
        const int idx = kPhases * t + p;
        const double d = (idx - centre) / kPhases;
        const double sinc = std::fabs(d) < 1.0e-9 ? 1.0 : std::sin(kPi * d) / (kPi * d);
        const double r = (idx - centre) / centre;
        const double w = i0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0(beta);
        mInterp[(size_t)p][(size_t)t] = (float)(sinc * w);
        sum += sinc * w;
      }
      for (int t = 0; t < kTaps; ++t)
        mInterp[(size_t)p][(size_t)t] /= (float)sum;
    }
  }

  double mSampleRate = 44100.0;
  std::vector<float> mAudio[kMaxChannels];
  std::array<float, 64> mHist[kMaxChannels];
  std::array<std::array<float, kTaps>, kPhases> mInterp;
  std::vector<float> mQueueVal, mBox;
  std::vector<int64_t> mQueuePos;
  Fade mEnable;
  int mAudioMask = 0, mWrite = 0, mHistPos = 0;
  int mQueueSize = 0, mQueueMask = 0, mHead = 0, mTail = 0;
  int mMaxLook = 0, mLook = 88, mBoxPos = 0;
  int64_t mTime = 0;
  double mBoxSum = 88.0;
  float mCeiling = 1.0f, mRelease = 0.0f, mEnv = 1.0f, mGain = 1.0f;
};

} // namespace aiv
