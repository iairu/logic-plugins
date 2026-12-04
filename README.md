# Logic Pro Plugins by iairu

LogicAIV Alpha Release - Adjusting Vocals (Vocal Chain), inspired by Nectar 4, made with Gemini 3 Pro High and Antigravity alongside Gemini Deep Research, upgraded with Claude Fable 5.2 (2026-12-04)

![LogicAIV](Screenshots/1.png)
![LogicAIV](Screenshots/2.png)
![LogicAIV](Screenshots/3.png)

## LogicAIV – signal chain

AIV is an AUv3 effect (`aufx` / `fltr` / `iair`) for Logic Pro on mono and stereo
tracks. Every module can be switched on and off without clicks, and the
plug-in reports a constant latency so Logic's delay compensation stays valid
whatever is enabled.

| # | Module | What it does |
|---|--------|--------------|
| 1 | **Input** | Gain, polarity, DC blocker and an optional 4x-oversampled preamp colour |
| 2 | **Noise Gate** | Threshold with hysteresis, range, attack / hold / release |
| 3 | **Auto Level** | Slow gain rider towards a target level; only rides while the voice is present |
| 4 | **Pitch** | ±12 semitone shifter with waveform-aligned splicing (50 % = no shift) |
| 5 | **De-Esser** | Dynamic high shelf driven by a band-passed detector, with ratio and range |
| 6 | **Equalizer** | Low cut, low shelf, bell, high shelf, high cut; bands match the analog curves up to 20 kHz, and the curve shown in the UI is the kernel's own response |
| 7 | **Compressor (FET)** | Fixed threshold driven by Input, soft knee, programme-dependent release, optional auto make-up |
| 8 | **Saturation** | Tape (odd harmonics) or Tube (even harmonics), 4x oversampled, loudness-compensated |
| 9 | **Delay** | Interpolated echo with filtered, soft-limited feedback |
| 10 | **Reverb** | 8-line feedback delay network with size and damping |
| 11 | **True-Peak Limiter** | Look-ahead limiter working on the 4x interpolated peak |
| 12 | **Master** | Output gain, bypass, Smart Assist, meters |

**Smart Assist** listens to the spectral balance and, only when needed, eases
back boomy low mids in the EQ, backs off the saturation drive when it turns
harsh, and pads an input that is hitting the preamp too hard. The UI shows
when it is acting.

**Latency**: two oversampled stages (88 samples) plus the limiter look-ahead
and its peak detector: 201 samples (4.6 ms) at 44.1 kHz with the default 2 ms
look-ahead.

**Factory presets**: Prominent, Bright, Warm.

### Building

Open `LogicAIV/AIV.xcodeproj` in Xcode and build the `AIV macOS` scheme; see
`LogicAIV/INSTALL.md` for installing the result into Logic Pro.

### DSP tests

The signal processing is plain C++ and can be measured without Xcode:

```bash
cd LogicAIV/Tests && ./run_tests.sh
```

The harness renders test signals through the kernel and checks latency and
null behaviour, filter responses, compressor and limiter curves, harmonic and
aliasing levels, click-free switching, automation timing and stability.
