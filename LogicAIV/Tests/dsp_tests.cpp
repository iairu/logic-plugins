//
//  dsp_tests.cpp
//  Offline measurements of the AIV DSP kernel.
//
//  This compiles the very same headers the Audio Unit uses, renders test
//  signals through the kernel and checks what comes out: unity when everything
//  is off, reported latency, EQ curves, compressor law, limiter ceiling (true
//  peak), aliasing of the saturators, reverb decay time, pitch accuracy, and
//  robustness under random automation.
//
//  Run with ./run_tests.sh (needs only a C++17 compiler, no Xcode).
//

#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <random>
#include <string>
#include <vector>

#include "AIVDSPKernel.hpp"

using Buffer = std::vector<float>;
static const double kPi = 3.14159265358979323846;
static int gFailures = 0;

#define P(name) AIVParameterAddress##name

static void check(bool ok, const char *what, const std::string &detail = "") {
  std::printf("  [%s] %s%s%s\n", ok ? " ok " : "FAIL", what,
              detail.empty() ? "" : "  ", detail.c_str());
  if (!ok)
    ++gFailures;
}
static std::string fmt(const char *f, double a = 0, double b = 0, double c = 0) {
  char buf[256];
  std::snprintf(buf, sizeof buf, f, a, b, c);
  return buf;
}
static double dB(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }

// MARK: Signal helpers

static Buffer sine(double freq, double amp, int n, double fs, double phase = 0) {
  Buffer b((size_t)n);
  for (int i = 0; i < n; ++i)
    b[(size_t)i] = (float)(amp * std::sin(2 * kPi * freq * i / fs + phase));
  return b;
}
static double rms(const Buffer &b, int from, int to) {
  double s = 0;
  for (int i = from; i < to; ++i)
    s += (double)b[(size_t)i] * b[(size_t)i];
  return std::sqrt(s / std::max(1, to - from));
}
static double peak(const Buffer &b, int from, int to) {
  double p = 0;
  for (int i = from; i < to; ++i)
    p = std::max(p, (double)std::fabs(b[(size_t)i]));
  return p;
}
/// Amplitude of one frequency component (Hann-windowed single-bin DFT).
static double tone(const Buffer &b, int from, int to, double freq, double fs) {
  double re = 0, im = 0, wsum = 0;
  const int n = to - from;
  for (int i = 0; i < n; ++i) {
    const double w = 0.5 - 0.5 * std::cos(2 * kPi * i / (n - 1));
    const double ph = 2 * kPi * freq * i / fs;
    re += w * b[(size_t)(from + i)] * std::cos(ph);
    im += w * b[(size_t)(from + i)] * std::sin(ph);
    wsum += w;
  }
  return 2.0 * std::sqrt(re * re + im * im) / wsum;
}
/// True peak by brute-force 16x windowed-sinc interpolation.
static double truePeak(const Buffer &b, int from, int to) {
  const int half = 48, os = 16;
  double p = 0;
  for (int i = std::max(from, half); i < std::min(to, (int)b.size() - half); ++i)
    for (int k = 0; k < os; ++k) {
      const double frac = (double)k / os;
      double acc = 0;
      for (int t = -half + 1; t <= half; ++t) {
        const double d = t - frac;
        const double sinc = std::fabs(d) < 1e-12 ? 1.0 : std::sin(kPi * d) / (kPi * d);
        const double w = 0.5 + 0.5 * std::cos(kPi * d / half);
        acc += b[(size_t)(i + t)] * sinc * w;
      }
      p = std::max(p, std::fabs(acc));
    }
  return p;
}

// MARK: Kernel wrapper

struct Chain {
  AIVDSPKernel kernel;
  double fs;
  int channels;
  explicit Chain(double sampleRate = 44100.0, int ch = 2) : fs(sampleRate), channels(ch) {}
  void set(AUParameterAddress a, float v) { kernel.setParameter(a, v); }
  void start() { kernel.initialize(channels, fs); }

  void render(const Buffer &inL, const Buffer &inR, Buffer &outL, Buffer &outR,
              int block = 256) {
    const int n = (int)inL.size();
    outL.assign((size_t)n, 0.0f);
    outR.assign((size_t)n, 0.0f);
    Buffer l = inL, r = inR;
    for (int pos = 0; pos < n; pos += block) {
      const int count = std::min(block, n - pos);
      float *in[2] = {l.data() + pos, r.data() + pos};
      float *out[2] = {outL.data() + pos, outR.data() + pos};
      kernel.processWithEvents(in, out, pos, (AUAudioFrameCount)count, channels, nullptr);
    }
  }
  Buffer render(const Buffer &in, int block = 256) {
    Buffer l, r;
    render(in, in, l, r, block);
    return l;
  }
};

// MARK: Tests

static void testTransparency() {
  std::puts("\nEverything off: unity gain, exact latency");
  for (double fs : {44100.0, 48000.0, 96000.0}) {
    Chain c(fs);
    c.start();
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> u(-0.9f, 0.9f);
    Buffer in(20000);
    for (auto &v : in)
      v = u(rng);
    Buffer out = c.render(in, 333);
    const int lat = c.kernel.latencySamples();
    double err = 0;
    for (int i = lat; i < (int)in.size(); ++i)
      err = std::max(err, (double)std::fabs(out[(size_t)i] - in[(size_t)(i - lat)]));
    check(err == 0.0, "bit-exact delayed copy of the input",
          fmt("fs=%.0f latency=%.0f samples (%.2f ms)", fs, lat, 1000.0 * lat / fs));
  }
  {
    // Latency must not move when modules are switched on.
    Chain c;
    for (auto a : {P(GateEnable), P(DeesserEnable), P(EQEnable), P(CompEnable),
                   P(SatEnable), P(LimiterEnable), P(AutoLevelEnable)})
      c.set(a, 1);
    c.set(P(Saturation), 20);
    c.set(P(EQLowCutFreq), 20);
    c.set(P(GateThresh), -80);
    c.set(P(CompThresh), -30);
    c.start();
    Buffer in(8000, 0.0f);
    in[1000] = 0.05f;
    Buffer out = c.render(in);
    int at = 0;
    for (int i = 0; i < (int)out.size(); ++i)
      if (std::fabs(out[(size_t)i]) > std::fabs(out[(size_t)at]))
        at = i;
    check(at - 1000 == c.kernel.latencySamples(), "latency unchanged with modules on",
          fmt("impulse arrives after %.0f samples, reported %.0f", at - 1000,
              c.kernel.latencySamples()));
  }
  {
    // Bypass is delayed by the same amount, so toggling it never shifts timing.
    Chain c;
    c.set(P(Bypass), 1);
    c.set(P(CompEnable), 1);
    c.start();
    Buffer in = sine(440, 0.5, 8000, 44100);
    Buffer out = c.render(in);
    const int lat = c.kernel.latencySamples();
    double err = 0;
    for (int i = lat; i < 8000; ++i)
      err = std::max(err, (double)std::fabs(out[(size_t)i] - in[(size_t)(i - lat)]));
    check(err == 0.0, "bypass is latency-compensated");
  }
}

static void testOversampler() {
  std::puts("\nOversampling filters (one 4x round trip, linear)");
  aiv::Oversampler4x os;
  os.prepare();
  const double fs = 44100;
  double worst = 0;
  for (double f : {100.0, 1000.0, 10000.0, 16000.0, 18000.0, 20000.0}) {
    Buffer in = sine(f, 0.5, 8192, fs), out(8192);
    os.reset();
    for (int i = 0; i < 8192; ++i)
      out[(size_t)i] = os.process(in[(size_t)i], [](float v) { return v; });
    const double g = dB(tone(out, 2048, 8192, f, fs) / 0.5);
    worst = std::max(worst, std::fabs(g));
    std::printf("      %7.0f Hz  %+.3f dB\n", f, g);
  }
  check(worst < 0.1, "flat within 0.1 dB to 20 kHz", fmt("worst %.3f dB", worst));
}

static void testEQ() {
  std::puts("\nEqualiser");
  // 1. Matched designs against the analog prototype.
  for (double fs : {44100.0, 96000.0}) {
    double worst = 0;
    for (int type = 0; type < 3; ++type)
      for (double f0 : {60.0, 250.0, 1000.0, 4000.0, 8000.0, 12000.0, 16000.0})
        for (double q : {0.4, 0.707, 1.5, 4.0})
          for (double g : {-12.0, -6.0, 3.0, 6.0, 12.0}) {
            if (type != 0 && q > 1.5)
              continue; // shelves are not used with a high Q
            const auto c = aiv::eqdesign::design((aiv::eqdesign::BandType)type, f0, q, g, fs);
            const auto a = aiv::eqdesign::prototype((aiv::eqdesign::BandType)type,
                                                    2 * kPi * f0 / fs, q, g);
            for (double f = 20; f < 20000; f *= 1.06) {
              const double want = 10 * std::log10(a.mag2(2 * kPi * f / fs));
              const double got = dB(c.magnitude(f, fs));
              worst = std::max(worst, std::fabs(want - got));
            }
          }
    check(worst < (fs < 50000 ? 1.5 : 0.6), "bands follow the analog curve up to 20 kHz",
          fmt("fs=%.0f worst deviation %.2f dB over all settings", fs, worst));
  }
  // 2. What the kernel renders equals what the display is told.
  Chain c;
  c.set(P(EQEnable), 1);
  c.set(P(SmartEnable), 0);
  c.set(P(EQLowCutFreq), 90);
  c.set(P(EQBand1Freq), 200);
  c.set(P(EQBand1Gain), -4);
  c.set(P(EQBand2Freq), 2500);
  c.set(P(EQBand2Gain), 5);
  c.set(P(EQBand2Q), 1.4f);
  c.set(P(EQBand3Freq), 10000);
  c.set(P(EQBand3Gain), 6);
  c.set(P(Cutoff), 16000);
  c.set(P(Resonance), 3);
  c.start();
  double worst = 0;
  for (double f : {40.0, 90.0, 200.0, 800.0, 2500.0, 6000.0, 10000.0, 15000.0, 18000.0}) {
    Buffer out = c.render(sine(f, 0.1, 16384, 44100));
    const double got = dB(tone(out, 8192, 16384, f, 44100) / 0.1);
    const double want = c.kernel.eqMagnitudeDb(f);
    worst = std::max(worst, std::fabs(got - want));
    std::printf("      %7.0f Hz  rendered %+6.2f dB   display %+6.2f dB\n", f, got, want);
  }
  check(worst < 0.05, "rendered response matches the displayed curve",
        fmt("worst %.3f dB", worst));
}

static void testCompressor() {
  std::puts("\nFET compressor");
  const double fs = 44100;
  auto run = [&](double levelDb, float input, float ratio, bool autoMakeup) {
    Chain c;
    c.set(P(CompEnable), 1);
    c.set(P(CompThresh), input);
    c.set(P(CompRatio), ratio);
    c.set(P(CompAttack), 1);
    c.set(P(CompRelease), 60);
    c.set(P(CompAutoMakeup), autoMakeup ? 1 : 0);
    c.start();
    Buffer out = c.render(sine(1000, std::pow(10, levelDb / 20), 88200, fs));
    return dB(peak(out, 80000, 88200));
  };
  // Threshold is -20 dBFS; with 4:1, a 0 dBFS sine should come out near -15.
  const double o0 = run(0, 0, 4, false), o10 = run(-10, 0, 4, false),
               o30 = run(-30, 0, 4, false);
  std::printf("      4:1   in 0 -> %.2f   in -10 -> %.2f   in -30 -> %.2f dBFS\n", o0, o10, o30);
  check(std::fabs(o0 + 15.0) < 0.6 && std::fabs(o10 + 17.5) < 0.6, "static curve follows the ratio");
  check(std::fabs(o30 + 30.0) < 0.05, "untouched below the threshold");
  const double a = run(-10, 0, 4, true), b = run(-10, 12, 4, true), d = run(-10, -6, 8, true);
  std::printf("      auto make-up, -10 dBFS phrase: input 0 -> %.2f, +12 -> %.2f, -6 @8:1 -> %.2f\n", a, b, d);
  check(std::fabs(a + 10) < 0.5 && std::fabs(b + 10) < 0.5 && std::fabs(d + 10) < 0.5,
        "auto make-up keeps the loudness when Input is turned");

  // Stereo link: a loud left channel must pull the right down equally.
  Chain c;
  c.set(P(CompEnable), 1);
  c.set(P(CompRatio), 8);
  c.start();
  Buffer l = sine(500, 0.9, 44100, fs), r = sine(700, 0.05, 44100, fs), ol, orr;
  c.render(l, r, ol, orr);
  const double gl = dB(tone(ol, 30000, 44100, 500, fs) / 0.9);
  const double gr = dB(tone(orr, 30000, 44100, 700, fs) / 0.05);
  check(std::fabs(gl - gr) < 0.1, "stereo-linked", fmt("L %.2f dB, R %.2f dB", gl, gr));

  // Attack / release shape on a level step, and gain smoothness.
  Chain s;
  s.set(P(CompEnable), 1);
  s.set(P(CompRatio), 4);
  s.set(P(CompAttack), 5);
  s.set(P(CompRelease), 100);
  s.start();
  Buffer in(88200);
  for (int i = 0; i < 88200; ++i) {
    const double amp = (i > 22050 && i < 44100) ? 0.8 : 0.08;
    in[(size_t)i] = (float)(amp * std::sin(2 * kPi * 1000 * i / fs));
  }
  Buffer out = s.render(in);
  const int lat = s.kernel.latencySamples();
  const double early = peak(out, 22050 + lat, 22050 + lat + 44);
  const double settled = peak(out, 40000 + lat, 44000 + lat);
  std::printf("      step to -2 dBFS: first ms peaks %.2f dBFS, settles at %.2f dBFS\n",
              dB(early), dB(settled));
  check(early > settled * 1.5, "attack lets the transient through before clamping");
}

static void testGate() {
  std::puts("\nNoise gate");
  const double fs = 44100;
  Chain c;
  c.set(P(GateEnable), 1);
  c.set(P(GateThresh), -40);
  c.set(P(GateRange), -30);
  c.set(P(GateHold), 50);
  c.set(P(GateRelease), 100);
  c.start();
  // 0.5 s loud, 1 s at -50 dBFS (noise floor), 0.5 s loud again.
  Buffer in(88200);
  for (int i = 0; i < 88200; ++i) {
    const double amp = (i < 22050 || i > 66150) ? 0.3 : 0.003;
    in[(size_t)i] = (float)(amp * std::sin(2 * kPi * 300 * i / fs));
  }
  Buffer out = c.render(in);
  const int lat = c.kernel.latencySamples();
  const double open = dB(peak(out, 10000, 20000) / 0.3);
  const double closed = dB(peak(out, 55000, 65000) / 0.003);
  const double reopen = dB(peak(out, 66150 + lat + 441, 70000) / 0.3);
  std::printf("      open %.2f dB   closed %.2f dB   re-opened after 10 ms %.2f dB\n", open, closed, reopen);
  check(std::fabs(open) < 0.05, "transparent while open");
  check(std::fabs(closed + 30) < 0.5, "closes to the Range value");
  check(reopen > -0.5, "re-opens within the attack time");
  double maxStep = 0;
  for (int i = 20000; i < 66000; ++i)
    maxStep = std::max(maxStep, (double)std::fabs(out[(size_t)i] - out[(size_t)(i - 1)]));
  check(maxStep < 0.3 * 2 * kPi * 300 / fs * 1.5, "closing is click-free");
}

static void testDeEsser() {
  std::puts("\nDe-esser");
  const double fs = 44100;
  auto setup = [](Chain &c) {
    c.set(P(DeesserEnable), 1);
    c.set(P(DeesserThresh), -30);
    c.set(P(DeesserFreq), 6000);
    c.set(P(DeesserRatio), 6);
    c.set(P(DeesserRange), -10);
    c.start();
  };
  {
    Chain c;
    setup(c);
    Buffer out = c.render(sine(8000, 0.3, 44100, fs));
    const double g = dB(tone(out, 30000, 44100, 8000, fs) / 0.3);
    check(g < -7.0 && g > -10.6, "sibilant band is reduced, within Range", fmt("%.2f dB", g));
  }
  {
    // A vowel: strong fundamental, some harmonics up high. Must pass untouched.
    Chain c;
    setup(c);
    Buffer in = sine(220, 0.4, 44100, fs), hi = sine(7000, 0.03, 44100, fs);
    for (size_t i = 0; i < in.size(); ++i)
      in[i] += hi[i];
    Buffer out = c.render(in);
    const double g = dB(tone(out, 30000, 44100, 7000, fs) / 0.03);
    check(std::fabs(g) < 0.2, "bright vowel keeps its top end", fmt("%.2f dB at 7 kHz", g));
  }
}

static void testSaturation() {
  std::puts("\nSaturation (harmonics and aliasing)");
  const double fs = 44100;
  auto measure = [&](const char *name, Chain &c) {
    c.start();
    const double f = 5000;
    Buffer out = c.render(sine(f, 0.5, 32768, fs));
    const double fund = tone(out, 8192, 32768, f, fs);
    const double h2 = tone(out, 8192, 32768, 2 * f, fs), h3 = tone(out, 8192, 32768, 3 * f, fs);
    // Harmonics 5..9 of 5 kHz fold back to these frequencies if not removed.
    double alias = 0;
    for (int h = 5; h <= 9; ++h) {
      double fa = std::fmod(h * f, fs);
      if (fa > fs / 2)
        fa = fs - fa;
      alias = std::max(alias, tone(out, 8192, 32768, fa, fs));
    }
    std::printf("      %-22s level %+.2f dB  H2 %.1f dB  H3 %.1f dB  worst alias %.1f dB\n",
                name, dB(fund / 0.5), dB(h2 / fund), dB(h3 / fund), dB(alias / fund));
    return std::array<double, 4>{dB(fund / 0.5), dB(h2 / fund), dB(h3 / fund), dB(alias / fund)};
  };
  Chain pre;
  pre.set(P(Saturation), 60);
  pre.set(P(SmartEnable), 0);
  auto a = measure("preamp colour 60 %", pre);
  check(a[2] > -40 && a[3] < -70, "preamp: odd harmonics, aliasing below -70 dB");

  Chain tape;
  tape.set(P(SatEnable), 1);
  tape.set(P(SatDrive), 60);
  tape.set(P(SatType), 0);
  tape.set(P(SmartEnable), 0);
  auto t = measure("tape 60 %", tape);
  check(t[2] > -40 && t[1] < -70 && t[3] < -65, "tape: odd harmonics only, aliasing below -65 dB");

  Chain tube;
  tube.set(P(SatEnable), 1);
  tube.set(P(SatDrive), 60);
  tube.set(P(SatType), 1);
  tube.set(P(SmartEnable), 0);
  auto u = measure("tube 60 %", tube);
  check(u[1] > -40 && u[3] < -65, "tube: even harmonics, aliasing below -65 dB");

  // Loudness: a -18 dBFS RMS signal should stay near its level at any drive.
  double worst = 0;
  for (float drive : {0.0f, 25.0f, 50.0f, 100.0f})
    for (int type = 0; type < 2; ++type) {
      Chain c;
      c.set(P(SatEnable), 1);
      c.set(P(SatDrive), drive);
      c.set(P(SatType), (float)type);
      c.set(P(SmartEnable), 0);
      c.start();
      Buffer out = c.render(sine(300, 0.178, 32768, fs));
      worst = std::max(worst, std::fabs(dB(rms(out, 8192, 32768) / (0.178 / std::sqrt(2.0)))));
    }
  check(worst < 2.5, "drive changes the tone, not the loudness", fmt("level moves at most %.2f dB", worst));

  // Small signals pass flat (the emphasis filters cancel exactly).
  Chain flat;
  flat.set(P(SatEnable), 1);
  flat.set(P(SatDrive), 0);
  flat.set(P(SatType), 1);
  flat.start();
  double dev = 0;
  for (double f : {100.0, 1000.0, 5000.0, 12000.0, 18000.0}) {
    Buffer out = flat.render(sine(f, 0.001, 16384, fs));
    dev = std::max(dev, std::fabs(dB(tone(out, 8192, 16384, f, fs) / 0.001)));
  }
  check(dev < 0.1, "flat at low level", fmt("worst %.3f dB", dev));
}

static void testLimiter() {
  std::puts("\nTrue-peak limiter");
  const double fs = 44100;
  for (float ceiling : {-1.0f, -0.1f, -3.0f}) {
    Chain c;
    c.set(P(LimiterEnable), 1);
    c.set(P(LimiterCeiling), ceiling);
    c.start();
    // Worst cases: fs/4 sine sampled off its peaks (+3 dB between samples),
    // hot noise bursts band-limited to 16 kHz, and a square-ish wave.
    aiv::SVF lp[4];
    for (auto &f : lp)
      f.set(aiv::SVF::LowPass, 16000.0, 0.7071, fs);
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> u(-1.0f, 1.0f);
    Buffer in(120000);
    for (int i = 0; i < 120000; ++i) {
      float v;
      if (i < 40000)
        v = (float)(1.2 * std::sin(2 * kPi * 0.25 * i + kPi / 4));
      else if (i < 80000)
      {
        double n = u(rng);
        for (auto &f : lp)
          n = f.process(n);
        v = ((i / 3000) % 2 ? 2.5f : 0.25f) * (float)n;
      } else
        v = (float)(1.5 * std::tanh(4 * std::sin(2 * kPi * 997 * i / fs)));
      in[(size_t)i] = v;
    }
    Buffer out = c.render(in);
    const double tp = dB(truePeak(out, 1000, 119000));
    check(tp <= ceiling + 0.15, "output true peak stays under the ceiling",
          fmt("ceiling %.1f dBTP, measured %.2f dBTP", ceiling, tp));
  }
  {
    Chain c;
    c.set(P(LimiterEnable), 1);
    c.set(P(LimiterCeiling), -1);
    c.start();
    Buffer in = sine(1000, 0.5, 20000, fs);
    Buffer out = c.render(in);
    const int lat = c.kernel.latencySamples();
    double err = 0;
    for (int i = lat; i < 20000; ++i)
      err = std::max(err, (double)std::fabs(out[(size_t)i] - in[(size_t)(i - lat)]));
    check(err < 1e-6, "transparent below the ceiling");
  }
  {
    // Distortion while limiting 6 dB on a low sine: gain must move smoothly.
    Chain c;
    c.set(P(LimiterEnable), 1);
    c.set(P(LimiterCeiling), -6);
    c.start();
    Buffer out = c.render(sine(100, 1.0, 88200, fs));
    const double f1 = tone(out, 44100, 88200, 100, fs), f3 = tone(out, 44100, 88200, 300, fs);
    check(dB(f3 / f1) < -30, "low distortion on sustained bass", fmt("H3 %.1f dB", dB(f3 / f1)));
  }
}

static void testReverb() {
  std::puts("\nReverb");
  const double fs = 44100;
  for (float size : {20.0f, 50.0f, 80.0f}) {
    Chain c;
    c.set(P(ReverbEnable), 1);
    c.set(P(ReverbSize), size);
    c.set(P(ReverbDamp), 0);
    c.set(P(ReverbMix), 100);
    c.start();
    const int n = (int)(fs * 8);
    Buffer in((size_t)n, 0.0f), l, r;
    // Band-limited burst around 1 kHz so the measurement is about mid decay.
    for (int i = 0; i < 2000; ++i)
      in[(size_t)i] = (float)(0.5 * std::sin(2 * kPi * 1000 * i / fs) * std::sin(kPi * i / 2000.0));
    c.render(in, in, l, r);
    // Schroeder backward integration, fit -5..-25 dB.
    std::vector<double> edc((size_t)n);
    double acc = 0;
    for (int i = n - 1; i >= 0; --i) {
      acc += (double)l[(size_t)i] * l[(size_t)i];
      edc[(size_t)i] = acc;
    }
    int t5 = 0, t25 = 0;
    for (int i = 0; i < n; ++i) {
      const double d = 10 * std::log10(edc[(size_t)i] / edc[0] + 1e-30);
      if (!t5 && d < -5)
        t5 = i;
      if (!t25 && d < -25) {
        t25 = i;
        break;
      }
    }
    const double rt = 3.0 * (t25 - t5) / fs;
    const double want = 0.3 * std::pow(20.0, size / 100.0);
    double lr = 0, ll = 0, rr = 0;
    for (int i = 4000; i < 60000; ++i) {
      lr += (double)l[(size_t)i] * r[(size_t)i];
      ll += (double)l[(size_t)i] * l[(size_t)i];
      rr += (double)r[(size_t)i] * r[(size_t)i];
    }
    const double corr = lr / std::sqrt(ll * rr + 1e-30);
    check(std::fabs(rt - want) / want < 0.2, "decay time matches the Size setting",
          fmt("size %.0f %%: RT60 %.2f s (target %.2f s)", size, rt, want));
    check(std::fabs(corr) < 0.35, "left and right tails are decorrelated", fmt("correlation %.2f", corr));
  }
  {
    // Wet loudness on steady noise, and that Size does not change it much.
    double levels[2];
    int k = 0;
    for (float size : {20.0f, 80.0f}) {
      Chain c;
      c.set(P(ReverbEnable), 1);
      c.set(P(ReverbSize), size);
      c.set(P(ReverbMix), 100);
      c.set(P(ReverbDamp), 30);
      c.start();
      std::mt19937 rng(3);
      std::normal_distribution<float> g(0.0f, 0.1f);
      Buffer in(44100 * 8);
      for (auto &v : in)
        v = g(rng);
      Buffer out = c.render(in);
      levels[k++] = dB(rms(out, 44100 * 6, 44100 * 8) / 0.1);
    }
    std::printf("      100 %% wet level on noise: size 20 %% %+.1f dB, size 80 %% %+.1f dB\n", levels[0], levels[1]);
    check(std::fabs(levels[0] - levels[1]) < 3 && levels[0] < 0 && levels[0] > -12,
          "wet level is sensible and independent of Size");
  }
}

static void testDelay() {
  std::puts("\nDelay");
  const double fs = 44100;
  Chain c;
  c.set(P(DelayEnable), 1);
  c.set(P(DelayTime), 0.2f);
  c.set(P(DelayFeedback), 50);
  c.set(P(DelayMix), 50);
  c.start();
  Buffer in(44100, 0.0f);
  for (int i = 0; i < 400; ++i)
    in[(size_t)(1000 + i)] = (float)(0.5 * std::sin(2 * kPi * 1000 * i / fs) * std::sin(kPi * i / 400.0));
  Buffer out = c.render(in);
  const int lat = c.kernel.latencySamples(), d = (int)(0.2 * fs);
  const double e0 = rms(out, 1000 + lat, 1400 + lat), e1 = rms(out, 1000 + lat + d, 1400 + lat + d),
               e2 = rms(out, 1000 + lat + 2 * d, 1400 + lat + 2 * d);
  std::printf("      dry %.1f dB, first echo %.1f dB, second echo %.1f dB\n", dB(e0), dB(e1), dB(e2));
  check(std::fabs(dB(e1 / e0)) < 0.3, "first echo lands on time at the mix level");
  check(dB(e2 / e1) < -5.5 && dB(e2 / e1) > -8.0, "each repeat drops by the feedback amount (and darkens)");
}

static void testPitch() {
  std::puts("\nPitch shifter");
  const double fs = 44100;
  for (float semis : {7.0f, -5.0f, 12.0f}) {
    Chain c;
    c.set(P(PitchEnable), 1);
    c.set(P(PitchAmount), 50 + semis / 12 * 50);
    c.start();
    // A voice-like tone: 150 Hz with harmonics.
    const int n = 88200;
    Buffer in((size_t)n);
    for (int i = 0; i < n; ++i) {
      double v = 0;
      for (int h = 1; h <= 8; ++h)
        v += std::sin(2 * kPi * 150 * h * i / fs) / h;
      in[(size_t)i] = (float)(0.2 * v);
    }
    Buffer out = c.render(in);
    const double want = 150 * std::pow(2.0, semis / 12.0);
    double best = 0, bestF = 0;
    for (double f = want * 0.94; f < want * 1.06; f *= 1.001) {
      const double a = tone(out, 22050, 88200, f, fs);
      if (a > best) {
        best = a;
        bestF = f;
      }
    }
    // Ripple of the short-term level: a plain two-tap shifter warbles here.
    double lo = 1e9, hi = 0;
    for (int i = 22050; i + 2205 < n; i += 441) {
      const double e = rms(out, i, i + 2205);
      lo = std::min(lo, e);
      hi = std::max(hi, e);
    }
    const double cents = 1200 * std::log2(bestF / want);
    check(std::fabs(cents) < 15, "lands on pitch", fmt("%+.0f st: off by %+.1f cents", semis, cents));
    check(dB(hi / lo) < 3.0, "steady level (no warble)", fmt("level ripple %.2f dB", dB(hi / lo)));
  }
  {
    Chain c;
    c.set(P(PitchEnable), 1);
    c.set(P(PitchAmount), 50);
    c.start();
    Buffer in = sine(440, 0.5, 8000, fs), out = c.render(in);
    const int lat = c.kernel.latencySamples();
    double err = 0;
    for (int i = lat; i < 8000; ++i)
      err = std::max(err, (double)std::fabs(out[(size_t)i] - in[(size_t)(i - lat)]));
    check(err == 0.0, "exactly transparent at 50 % (no shift)");
  }
}

static void testAutoLevel() {
  std::puts("\nAuto level");
  const double fs = 44100;
  for (double inDb : {-30.0, -10.0}) {
    Chain c;
    c.set(P(AutoLevelEnable), 1);
    c.set(P(AutoLevelTarget), -18);
    c.set(P(AutoLevelRange), 15);
    c.set(P(AutoLevelSpeed), 70);
    c.start();
    const int n = 44100 * 6;
    Buffer in = sine(400, std::pow(10, inDb / 20) * std::sqrt(2.0), n, fs);
    // Two seconds of near-silence in the middle: the gain must hold, not climb.
    for (int i = 44100 * 3; i < 44100 * 5; ++i)
      in[(size_t)i] *= 0.001f;
    Buffer out = c.render(in);
    const double level = dB(rms(out, 44100 * 2, 44100 * 3));
    const double pauseGain = dB(rms(out, (int)(44100 * 4.5), 44100 * 5) / rms(in, (int)(44100 * 4.5), 44100 * 5));
    const double wantGain = -18 - inDb;
    check(std::fabs(level + 18) < 1.0, "rides the voice to the target",
          fmt("in %.0f dBFS RMS -> %.1f dBFS RMS", inDb, level));
    check(std::fabs(pauseGain - wantGain) < 1.0, "gain is frozen during pauses",
          fmt("gain in the pause %.1f dB", pauseGain));
  }
}

static void testSmart() {
  std::puts("\nSmart supervisor");
  const double fs = 44100;
  auto mudCut = [&](double mudAmp) {
    Chain c;
    c.set(P(EQEnable), 1);
    c.set(P(EQLowCutFreq), 20);
    c.start();
    Buffer in = sine(300, mudAmp, 88200, fs), core = sine(1200, 0.1, 88200, fs);
    for (size_t i = 0; i < in.size(); ++i)
      in[i] += core[i];
    Buffer out = c.render(in);
    return dB(tone(out, 60000, 88200, 300, fs) / mudAmp);
  };
  const double balanced = mudCut(0.1), muddy = mudCut(0.5);
  std::printf("      300 Hz band: balanced voice %+.2f dB, boomy voice %+.2f dB\n", balanced, muddy);
  check(std::fabs(balanced) < 0.1, "balanced voice is left alone");
  check(muddy < -2.0 && muddy > -5.5, "boomy low mids are eased back, gently");
}

static void testClicks() {
  std::puts("\nSwitching modules while audio plays");
  const double fs = 44100;
  const AUParameterAddress toggles[] = {P(GateEnable), P(DeesserEnable), P(EQEnable),
                                        P(CompEnable), P(SatEnable), P(DelayEnable),
                                        P(ReverbEnable), P(LimiterEnable), P(AutoLevelEnable),
                                        P(Bypass), P(PhaseInvert)};
  const char *names[] = {"gate", "de-esser", "eq", "compressor", "saturator", "delay",
                         "reverb", "limiter", "auto level", "bypass", "polarity"};
  double worst = 0;
  const char *worstName = "";
  for (int t = 0; t < 11; ++t) {
    Chain c;
    c.set(P(EQBand2Gain), 6);
    c.set(P(GateThresh), -60);
    c.start();
    Buffer in = sine(80, 0.4, 44100, fs), l, r;
    // Toggle in the middle of a block boundary sequence.
    l.assign(44100, 0);
    for (int pos = 0; pos < 44100; pos += 128) {
      if (pos == 128 * 100)
        c.set(toggles[t], 1);
      if (pos == 128 * 220)
        c.set(toggles[t], 0);
      const int count = std::min(128, 44100 - pos);
      float *inP[2] = {in.data() + pos, in.data() + pos};
      Buffer tmp((size_t)count);
      float *outP[2] = {l.data() + pos, tmp.data()};
      c.kernel.processWithEvents(inP, outP, pos, (AUAudioFrameCount)count, 2, nullptr);
    }
    // An 80 Hz sine at 0.4 has a maximum second difference of ~5e-5.
    double maxD2 = 0;
    for (int i = 2000; i < 44100; ++i)
      maxD2 = std::max(maxD2, (double)std::fabs(l[(size_t)i] - 2 * l[(size_t)(i - 1)] + l[(size_t)(i - 2)]));
    if (maxD2 > worst) {
      worst = maxD2;
      worstName = names[t];
    }
  }
  check(worst < 0.004, "no clicks when toggling any module",
        fmt((std::string("largest discontinuity %.5f (") + worstName + ")").c_str(), worst));
}

static void testRobustness() {
  std::puts("\nRandom automation (stability)");
  struct Range { AUParameterAddress a; float lo, hi; };
  const Range ranges[] = {
      {P(Gain), 0, 1}, {P(Bypass), 0, 1}, {P(PitchAmount), 0, 100}, {P(PitchSpeed), 0, 100},
      {P(EQBand1Freq), 20, 500}, {P(EQBand1Gain), -12, 12}, {P(EQBand1Q), 0.1f, 10},
      {P(EQBand2Freq), 200, 5000}, {P(EQBand2Gain), -12, 12}, {P(EQBand2Q), 0.1f, 10},
      {P(EQBand3Freq), 2000, 20000}, {P(EQBand3Gain), -12, 12}, {P(EQBand3Q), 0.1f, 10},
      {P(CompThresh), -48, 12}, {P(CompRatio), 1, 20}, {P(CompAttack), 0.1f, 100},
      {P(CompRelease), 50, 1100}, {P(CompMakeup), 0, 24}, {P(SatDrive), 0, 100},
      {P(SatType), 0, 1}, {P(DelayTime), 0, 2}, {P(DelayFeedback), 0, 100},
      {P(DelayMix), 0, 100}, {P(ReverbSize), 0, 100}, {P(ReverbDamp), 0, 100},
      {P(ReverbMix), 0, 100}, {P(AutoLevelTarget), -60, 0}, {P(AutoLevelRange), 0, 40},
      {P(AutoLevelSpeed), 0, 100}, {P(DeesserThresh), -60, 0}, {P(DeesserFreq), 2000, 12000},
      {P(DeesserRatio), 1, 20}, {P(DeesserRange), -24, 0}, {P(InputGain), -24, 24},
      {P(Saturation), 0, 100}, {P(PhaseInvert), 0, 1}, {P(GateThresh), -80, 0},
      {P(GateRange), -80, 0}, {P(GateAttack), 0.01f, 100}, {P(GateHold), 0, 1000},
      {P(GateRelease), 10, 2000}, {P(GateHysteresis), 0, 12}, {P(Cutoff), 20, 20000},
      {P(Resonance), -20, 20}, {P(LimiterCeiling), -6, 0}, {P(LimiterLookahead), 0.1f, 5},
      {P(CompAutoMakeup), 0, 1}, {P(GateEnable), 0, 1}, {P(DeesserEnable), 0, 1},
      {P(EQEnable), 0, 1}, {P(CompEnable), 0, 1}, {P(SatEnable), 0, 1}, {P(DelayEnable), 0, 1},
      {P(ReverbEnable), 0, 1}, {P(PitchEnable), 0, 1}, {P(LimiterEnable), 0, 1},
      {P(AutoLevelEnable), 0, 1}, {P(EQLowCutFreq), 20, 500}, {P(SmartEnable), 0, 1}};
  const int count = (int)(sizeof ranges / sizeof ranges[0]);
  for (double fs : {44100.0, 192000.0}) {
    Chain c(fs);
    c.start();
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    bool finite = true;
    double maxOut = 0;
    Buffer inL(512), inR(512), outL(512), outR(512);
    const int blocks = (int)(fs * 30 / 512);
    for (int b = 0; b < blocks; ++b) {
      for (int k = 0; k < 6; ++k) {
        const Range &r = ranges[(size_t)(u(rng) * count) % (size_t)count];
        c.set(r.a, r.lo + u(rng) * (r.hi - r.lo));
      }
      const float amp = (b / 200) % 3 == 2 ? 0.0f : 1.0f; // with silent stretches
      for (int i = 0; i < 512; ++i) {
        inL[(size_t)i] = amp * (2 * u(rng) - 1);
        inR[(size_t)i] = amp * (2 * u(rng) - 1);
      }
      float *in[2] = {inL.data(), inR.data()}, *out[2] = {outL.data(), outR.data()};
      const int n = 1 + (int)(u(rng) * 511);
      c.kernel.processWithEvents(in, out, 0, (AUAudioFrameCount)n, 2, nullptr);
      for (int i = 0; i < n; ++i) {
        finite = finite && std::isfinite(outL[(size_t)i]) && std::isfinite(outR[(size_t)i]);
        maxOut = std::max(maxOut, (double)std::max(std::fabs(outL[(size_t)i]), std::fabs(outR[(size_t)i])));
      }
    }
    check(finite && maxOut < 64.0, "30 s of random parameter jumps: finite and bounded",
          fmt("fs=%.0f peak %.1f dBFS", fs, dB(maxOut)));
  }
  {
    // Mono.
    Chain c(48000, 1);
    for (auto a : {P(GateEnable), P(DeesserEnable), P(EQEnable), P(CompEnable), P(SatEnable),
                   P(DelayEnable), P(ReverbEnable), P(PitchEnable), P(LimiterEnable), P(AutoLevelEnable)})
      c.set(a, 1);
    c.set(P(PitchAmount), 60);
    c.start();
    Buffer in = sine(200, 0.3, 48000, 48000), out(48000);
    float *i1[1] = {in.data()}, *o1[1] = {out.data()};
    c.kernel.processWithEvents(i1, o1, 0, 48000, 1, nullptr);
    bool finite = true;
    for (float v : out)
      finite = finite && std::isfinite(v);
    check(finite && rms(out, 24000, 48000) > 0.01, "mono operation");
  }
  {
    // Sample-accurate automation: an event in the middle of a block.
    Chain c;
    c.start();
    Buffer in(1024, 0.5f), out(1024);
    AURenderEvent ev{};
    ev.parameter.next = nullptr;
    ev.parameter.eventSampleTime = 5000 + 300;
    ev.parameter.eventType = AURenderEventParameter;
    ev.parameter.parameterAddress = P(Gain);
    ev.parameter.value = 0.0f;
    float *i2[2] = {in.data(), in.data()};
    Buffer tmp(1024);
    float *o2[2] = {out.data(), tmp.data()};
    c.kernel.processWithEvents(i2, o2, 5000, 1024, 2, &ev);
    // The output gain acts on the output sample the event is stamped with.
    // Reference: the same block without the event.
    Chain ref;
    ref.start();
    Buffer refOut(1024), tmp2(1024);
    float *o3[2] = {refOut.data(), tmp2.data()};
    ref.kernel.processWithEvents(i2, o3, 5000, 1024, 2, nullptr);
    bool sameBefore = true;
    for (int i = 0; i < 300; ++i)
      sameBefore = sameBefore && out[(size_t)i] == refOut[(size_t)i];
    check(sameBefore && out[310] < refOut[310] &&
              out[1023] < 0.6f * refOut[1023],
          "automation events take effect at their sample position");
  }
}

static void benchmark() {
  std::puts("\nCPU");
  Chain c;
  for (auto a : {P(GateEnable), P(DeesserEnable), P(EQEnable), P(CompEnable), P(SatEnable),
                 P(DelayEnable), P(ReverbEnable), P(PitchEnable), P(LimiterEnable), P(AutoLevelEnable)})
    c.set(a, 1);
  c.set(P(PitchAmount), 62);
  c.set(P(Saturation), 40);
  c.start();
  std::mt19937 rng(5);
  std::normal_distribution<float> g(0.0f, 0.1f);
  Buffer in(44100 * 20), l, r;
  for (auto &v : in)
    v = g(rng);
  const auto t0 = std::chrono::steady_clock::now();
  c.render(in, in, l, r, 512);
  const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::printf("      every module on, stereo, 44.1 kHz: %.1f %% of one core (this machine)\n", 100 * sec / 20);
}

int main() {
  std::puts("AIV DSP kernel measurements");
  testTransparency();
  testOversampler();
  testEQ();
  testGate();
  testAutoLevel();
  testPitch();
  testDeEsser();
  testCompressor();
  testSaturation();
  testSmart();
  testDelay();
  testReverb();
  testLimiter();
  testClicks();
  testRobustness();
  benchmark();
  std::printf("\n%s (%d failed)\n", gFailures ? "FAILED" : "ALL PASSED", gFailures);
  return gFailures ? 1 : 0;
}
