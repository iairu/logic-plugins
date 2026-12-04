import SwiftUI
import AIVFramework

// The panels appear in the rack in the order the signal runs through them.

// --- 1. Input ---
struct InputPanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    var body: some View {
        RackPanel(title: "Input") {
            VStack(alignment: .leading, spacing: 10) {
                KnobGrid {
                    ArcKnob(value: $viewModel.inputGain, range: -24...24, title: "Gain",
                            defaultValue: 0, format: AIVFormat.decibels)
                    ArcKnob(value: $viewModel.saturation, range: 0...100, title: "Colour",
                            defaultValue: 0, accent: .orange, format: AIVFormat.percent)

                    VStack(spacing: 6) {
                        SwiftUI.Button(action: { viewModel.phaseInvert = viewModel.phaseInvert > 0.5 ? 0 : 1 }) {
                            ZStack {
                                Circle()
                                    .fill(viewModel.phaseInvert > 0.5 ? Color.orange.opacity(0.85) : Color.white.opacity(0.1))
                                    .frame(width: 34, height: 34)
                                Text("Ø")
                                    .font(.system(size: 17, weight: .bold))
                                    .foregroundColor(viewModel.phaseInvert > 0.5 ? .white : .gray)
                            }
                            .frame(height: 60)
                        }
                        .buttonStyle(PlainButtonStyle())
                        .accessibilityLabel(Text("Polarity invert"))

                        Text("Polarity")
                            .font(.system(size: 9, weight: .semibold))
                            .foregroundColor(.gray)
                    }
                }
                HStack(spacing: 10) {
                    LevelMeter(levelDb: viewModel.meters.inputPeakDb, label: "IN")
                    SmartBadge(text: "PAD", amount: viewModel.meters.smartPad)
                }
            }
        }
    }
}

// --- 2. Gate ---
struct GatePanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    var body: some View {
        RackPanel(title: "Noise Gate", isEnabled: $viewModel.gateEnable) {
            VStack(alignment: .leading, spacing: 10) {
                KnobGrid {
                    ArcKnob(value: $viewModel.gateThresh, range: -80...0, title: "Threshold",
                            defaultValue: -45, format: AIVFormat.decibels)
                    ArcKnob(value: $viewModel.gateHysteresis, range: 0...12, title: "Hysteresis",
                            defaultValue: 6, format: AIVFormat.decibels)
                    ArcKnob(value: $viewModel.gateRange, range: -80...0, title: "Range",
                            defaultValue: -20, format: AIVFormat.decibels)
                    ArcKnob(value: $viewModel.gateAttack, range: 0.01...100, title: "Attack",
                            taper: .logarithmic, defaultValue: 1, format: AIVFormat.milliseconds)
                    ArcKnob(value: $viewModel.gateHold, range: 0...1000, title: "Hold",
                            defaultValue: 150, format: AIVFormat.milliseconds)
                    ArcKnob(value: $viewModel.gateRelease, range: 10...2000, title: "Release",
                            taper: .logarithmic, defaultValue: 300, format: AIVFormat.milliseconds)
                }
                ReductionMeter(reduction: viewModel.meters.gateReduction, fullScale: 40, label: "GATE", color: .cyan)
            }
        }
    }
}

// --- 3. Auto level ---
struct AutoLevelPanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    var body: some View {
        RackPanel(title: "Auto Level", isEnabled: $viewModel.autoLevelEnable) {
            VStack(alignment: .leading, spacing: 10) {
                KnobGrid {
                    ArcKnob(value: $viewModel.autoLevelTarget, range: -60...0, title: "Target",
                            defaultValue: -18, format: AIVFormat.decibels)
                    ArcKnob(value: $viewModel.autoLevelRange, range: 0...40, title: "Range",
                            defaultValue: 12, format: { String(format: "±%.1f dB", $0) })
                    ArcKnob(value: $viewModel.autoLevelSpeed, range: 0...100, title: "Speed",
                            defaultValue: 50, format: AIVFormat.percent)
                }
                HStack(spacing: 6) {
                    Text("RIDE")
                        .font(.system(size: 8, weight: .bold))
                        .foregroundColor(.gray)
                    Text(AIVFormat.decibels(viewModel.meters.autoLevelGain))
                        .font(.system(size: 9, weight: .medium, design: .monospaced))
                        .foregroundColor(.white.opacity(0.8))
                }
            }
        }
    }
}

// --- 4. Pitch and de-esser ---
struct PitchDeesserPanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    var body: some View {
        VStack(spacing: 15) {
            RackPanel(title: "Pitch", isEnabled: $viewModel.pitchEnable) {
                KnobGrid {
                    ArcKnob(value: $viewModel.pitchAmount, range: 0...100, title: "Shift",
                            defaultValue: 50, format: AIVFormat.semitones)
                    ArcKnob(value: $viewModel.pitchSpeed, range: 0...100, title: "Glide",
                            defaultValue: 20, format: AIVFormat.percent)
                }
            }

            RackPanel(title: "De-Esser", isEnabled: $viewModel.deesserEnable) {
                VStack(alignment: .leading, spacing: 10) {
                    KnobGrid {
                        ArcKnob(value: $viewModel.deesserThresh, range: -60...0, title: "Threshold",
                                defaultValue: -30, format: AIVFormat.decibels)
                        ArcKnob(value: $viewModel.deesserFreq, range: 2000...10000, title: "Frequency",
                                taper: .logarithmic, defaultValue: 6000, format: AIVFormat.hertz)
                        ArcKnob(value: $viewModel.deesserRatio, range: 1...20, title: "Ratio",
                                taper: .logarithmic, defaultValue: 5, format: AIVFormat.ratio)
                        ArcKnob(value: $viewModel.deesserRange, range: -24...0, title: "Range",
                                defaultValue: -8, format: AIVFormat.decibels)
                    }
                    ReductionMeter(reduction: viewModel.meters.deesserReduction, fullScale: 12, label: "DE-ESS", color: .purple)
                }
            }
        }
    }
}

// --- 5. Equaliser ---

/// The equaliser's response as designed by the kernel, 20 Hz - 20 kHz, ±18 dB.
struct EQCurveView: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    private static let frequencies: [Double] = (0..<160).map { 20.0 * pow(1000.0, Double($0) / 159.0) }
    private static let gridFrequencies: [Double] = [50, 100, 200, 500, 1000, 2000, 5000, 10000]
    private static let rangeDb = 18.0

    private func x(_ frequency: Double, _ width: CGFloat) -> CGFloat {
        CGFloat(log(frequency / 20.0) / log(1000.0)) * width
    }

    private func y(_ db: Double, _ height: CGFloat) -> CGFloat {
        let clamped = Swift.min(Swift.max(db, -EQCurveView.rangeDb), EQCurveView.rangeDb)
        return CGFloat(0.5 - clamped / (2 * EQCurveView.rangeDb)) * height
    }

    var body: some View {
        GeometryReader { geometry in
            let w = geometry.size.width
            let h = geometry.size.height
            let response = viewModel.eqResponse(at: EQCurveView.frequencies)
            ZStack {
                RoundedRectangle(cornerRadius: 4).fill(Color.black.opacity(0.35))

                // Grid: decades and ±6 / ±12 dB.
                Path { path in
                    for f in EQCurveView.gridFrequencies {
                        path.move(to: CGPoint(x: x(f, w), y: 0))
                        path.addLine(to: CGPoint(x: x(f, w), y: h))
                    }
                    for db in [-12.0, -6.0, 6.0, 12.0] {
                        path.move(to: CGPoint(x: 0, y: y(db, h)))
                        path.addLine(to: CGPoint(x: w, y: y(db, h)))
                    }
                }
                .stroke(Color.white.opacity(0.06), lineWidth: 1)

                Path { path in
                    path.move(to: CGPoint(x: 0, y: y(0, h)))
                    path.addLine(to: CGPoint(x: w, y: y(0, h)))
                }
                .stroke(Color.white.opacity(0.2), lineWidth: 1)

                Path { path in
                    for (index, f) in EQCurveView.frequencies.enumerated() where index < response.count {
                        let point = CGPoint(x: x(f, w), y: y(response[index], h))
                        if index == 0 {
                            path.move(to: point)
                        } else {
                            path.addLine(to: point)
                        }
                    }
                }
                .stroke(Color.cyan, style: StrokeStyle(lineWidth: 1.5, lineJoin: .round))
                .shadow(color: Color.cyan.opacity(0.5), radius: 3)
            }
            .clipShape(RoundedRectangle(cornerRadius: 4))
        }
        .frame(height: 90)
        .accessibilityHidden(true)
    }
}

struct EQPanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    private func band<Content: View>(_ title: String, _ color: Color,
                                     @ViewBuilder _ content: () -> Content) -> some View {
        VStack(alignment: .leading, spacing: 5) {
            Text(title)
                .font(.system(size: 9, weight: .bold))
                .foregroundColor(color)
            HStack(spacing: 4) {
                content()
            }
        }
    }

    var body: some View {
        RackPanel(title: "Equalizer", isEnabled: $viewModel.eqEnable) {
            VStack(alignment: .leading, spacing: 12) {
                EQCurveView(viewModel: viewModel)

                LazyVGrid(columns: [GridItem(.adaptive(minimum: 190), spacing: 12, alignment: .topLeading)],
                          alignment: .leading, spacing: 12) {
                    band("LOW CUT", .gray) {
                        ArcKnob(value: $viewModel.eqLowCut, range: 20...400, title: "Freq", size: 50, trackWidth: 3,
                                taper: .logarithmic, defaultValue: 80, accent: .gray, format: AIVFormat.hertz)
                    }
                    band("LOW SHELF", .blue) {
                        ArcKnob(value: $viewModel.eq1Freq, range: 30...600, title: "Freq", size: 50, trackWidth: 3,
                                taper: .logarithmic, defaultValue: 120, accent: .blue, format: AIVFormat.hertz)
                        ArcKnob(value: $viewModel.eq1Gain, range: -15...15, title: "Gain", size: 50, trackWidth: 3,
                                defaultValue: 0, accent: .blue, format: AIVFormat.decibels)
                    }
                    band("MID", .green) {
                        ArcKnob(value: $viewModel.eq2Freq, range: 150...8000, title: "Freq", size: 50, trackWidth: 3,
                                taper: .logarithmic, defaultValue: 1000, accent: .green, format: AIVFormat.hertz)
                        ArcKnob(value: $viewModel.eq2Gain, range: -15...15, title: "Gain", size: 50, trackWidth: 3,
                                defaultValue: 0, accent: .green, format: AIVFormat.decibels)
                        ArcKnob(value: $viewModel.eq2Q, range: 0.2...10, title: "Q", size: 50, trackWidth: 3,
                                taper: .logarithmic, defaultValue: 0.707, accent: .green, format: AIVFormat.q)
                    }
                    band("HIGH SHELF", .orange) {
                        ArcKnob(value: $viewModel.eq3Freq, range: 1500...16000, title: "Freq", size: 50, trackWidth: 3,
                                taper: .logarithmic, defaultValue: 8000, accent: .orange, format: AIVFormat.hertz)
                        ArcKnob(value: $viewModel.eq3Gain, range: -15...15, title: "Gain", size: 50, trackWidth: 3,
                                defaultValue: 0, accent: .orange, format: AIVFormat.decibels)
                    }
                    band("HIGH CUT", .gray) {
                        ArcKnob(value: $viewModel.cutoff, range: 1000...20000, title: "Freq", size: 50, trackWidth: 3,
                                taper: .logarithmic, defaultValue: 20000, accent: .gray, format: AIVFormat.highCut)
                        ArcKnob(value: $viewModel.resonance, range: -6...12, title: "Reso", size: 50, trackWidth: 3,
                                defaultValue: 0, accent: .gray, format: AIVFormat.decibels)
                    }
                }

                SmartBadge(text: "MUD CUT", amount: viewModel.meters.mudCut)
            }
        }
    }
}

// --- 6. Compressor ---
struct DynamicsPanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    var body: some View {
        RackPanel(title: "Compressor (FET)", isEnabled: $viewModel.compEnable) {
            VStack(alignment: .leading, spacing: 10) {
                KnobGrid {
                    ArcKnob(value: $viewModel.compInput, range: -48...12, title: "Input",
                            defaultValue: 0, format: AIVFormat.decibels)
                    ArcKnob(value: $viewModel.compRatio, range: 1...20, title: "Ratio",
                            taper: .logarithmic, defaultValue: 4, format: AIVFormat.ratio)
                    ArcKnob(value: $viewModel.compAttack, range: 0.1...100, title: "Attack",
                            taper: .logarithmic, defaultValue: 10, format: AIVFormat.milliseconds)
                    ArcKnob(value: $viewModel.compRelease, range: 50...1100, title: "Release",
                            taper: .logarithmic, defaultValue: 100, format: AIVFormat.milliseconds)
                    ArcKnob(value: $viewModel.compMakeup, range: 0...24, title: "Make-up",
                            defaultValue: 0, format: AIVFormat.decibels)
                        .opacity(viewModel.compAutoMakeup ? 0.35 : 1)
                        .disabled(viewModel.compAutoMakeup)

                    VStack(spacing: 6) {
                        Toggle("Auto make-up", isOn: $viewModel.compAutoMakeup)
                            .toggleStyle(SwitchToggleStyle(tint: .cyan))
                            .labelsHidden()
                            .frame(height: 60)
                        Text("Auto Make-up")
                            .font(.system(size: 9, weight: .semibold))
                            .foregroundColor(.gray)
                            .lineLimit(1)
                    }
                }
                ReductionMeter(reduction: viewModel.meters.compReduction, fullScale: 20, label: "GR", color: .orange)
            }
        }
    }
}

// --- 7. Saturation ---
struct SaturationPanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    var body: some View {
        RackPanel(title: "Saturation", isEnabled: $viewModel.satEnable) {
            VStack(alignment: .leading, spacing: 10) {
                HStack(alignment: .top, spacing: 20) {
                    ArcKnob(value: $viewModel.satDrive, range: 0...100, title: "Drive",
                            defaultValue: 25, accent: .orange, format: AIVFormat.percent)

                    VStack(alignment: .leading, spacing: 6) {
                        Text("Type")
                            .font(.system(size: 9, weight: .semibold))
                            .foregroundColor(.gray)
                        Picker("Type", selection: Binding(get: { Int(viewModel.satType.rounded()) },
                                                          set: { viewModel.satType = Double($0) })) {
                            Text("Tape").tag(0)
                            Text("Tube").tag(1)
                        }
                        .pickerStyle(SegmentedPickerStyle())
                        .labelsHidden()
                        .frame(width: 120)
                    }
                }
                SmartBadge(text: "HARSHNESS GUARD", amount: viewModel.meters.driveDamping)
            }
        }
    }
}

// --- 8. Delay and reverb ---
struct SpatialPanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    var body: some View {
        VStack(spacing: 15) {
            RackPanel(title: "Delay", isEnabled: $viewModel.delayEnable) {
                KnobGrid {
                    ArcKnob(value: $viewModel.delayTime, range: 0.02...2.0, title: "Time",
                            taper: .logarithmic, defaultValue: 0.25, format: AIVFormat.seconds)
                    ArcKnob(value: $viewModel.delayFeedback, range: 0...100, title: "Feedback",
                            defaultValue: 25, format: AIVFormat.percent)
                    ArcKnob(value: $viewModel.delayMix, range: 0...100, title: "Mix",
                            defaultValue: 15, format: AIVFormat.percent)
                }
            }

            RackPanel(title: "Reverb", isEnabled: $viewModel.reverbEnable) {
                KnobGrid {
                    ArcKnob(value: $viewModel.reverbSize, range: 0...100, title: "Size",
                            defaultValue: 50, format: AIVFormat.percent)
                    ArcKnob(value: $viewModel.reverbDamp, range: 0...100, title: "Damping",
                            defaultValue: 50, format: AIVFormat.percent)
                    ArcKnob(value: $viewModel.reverbMix, range: 0...100, title: "Mix",
                            defaultValue: 20, format: AIVFormat.percent)
                }
            }
        }
    }
}

// --- 9. Limiter ---
struct LimiterPanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    var body: some View {
        RackPanel(title: "True-Peak Limiter", isEnabled: $viewModel.limiterEnable) {
            VStack(alignment: .leading, spacing: 10) {
                KnobGrid {
                    ArcKnob(value: $viewModel.limiterCeiling, range: -6...0, title: "Ceiling",
                            defaultValue: -1, accent: .red, format: AIVFormat.decibels)
                    ArcKnob(value: $viewModel.limiterLookahead, range: 0.1...5, title: "Lookahead",
                            defaultValue: 2, accent: .red, format: AIVFormat.milliseconds)
                }
                ReductionMeter(reduction: viewModel.meters.limiterReduction, fullScale: 12, label: "LIMIT", color: .red)
            }
        }
    }
}

// --- 10. Output ---
struct OutputPanel: View {
    @ObservedObject var viewModel: AudioUnitViewModel

    var body: some View {
        RackPanel(title: "Master") {
            VStack(alignment: .leading, spacing: 10) {
                HStack(alignment: .top, spacing: 24) {
                    ArcKnob(value: $viewModel.gain, range: 0...1, title: "Output", size: 72, trackWidth: 5,
                            defaultValue: 1, format: AIVFormat.gain)

                    VStack(spacing: 6) {
                        Toggle("Smart assist", isOn: $viewModel.smartEnable)
                            .toggleStyle(SwitchToggleStyle(tint: .yellow))
                            .labelsHidden()
                            .frame(height: 60)
                        Text("Smart Assist")
                            .font(.system(size: 9, weight: .semibold))
                            .foregroundColor(.gray)
                    }

                    VStack(spacing: 6) {
                        Toggle("Bypass", isOn: Binding(get: { viewModel.bypass > 0.5 },
                                                       set: { viewModel.bypass = $0 ? 1 : 0 }))
                            .toggleStyle(SwitchToggleStyle(tint: .red))
                            .labelsHidden()
                            .frame(height: 60)
                        Text("Bypass")
                            .font(.system(size: 9, weight: .semibold))
                            .foregroundColor(.gray)
                    }
                }
                LevelMeter(levelDb: viewModel.meters.outputPeakDb, label: "OUT")
            }
        }
    }
}
