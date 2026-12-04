/*
See LICENSE folder for this sample’s licensing information.

Abstract:
The object managing the plug-in parameters.
*/

import Foundation
import AudioToolbox
import AIVFramework

/// Everything there is to know about one parameter.
///
/// Addresses and identifiers are stored in Logic projects and presets, and the
/// ranges define how recorded automation maps onto values. None of the three
/// may change for an existing parameter; new parameters get new addresses.
struct AIVParameterSpec {
    let address: AIVParameterAddress
    let identifier: String
    let name: String
    let min: AUValue
    let max: AUValue
    let defaultValue: AUValue
    let unit: AudioUnitParameterUnit
    var valueStrings: [String]? = nil
    /// Marks controls that Logic should show on a logarithmic scale.
    var logarithmic = false
}

/// Manages the AIV object's parameters.
class AIVDemoParameters {

    // MARK: - Parameter table

    private static func toggle(_ address: AIVParameterAddress, _ identifier: String,
                               _ name: String, on: Bool = false) -> AIVParameterSpec {
        AIVParameterSpec(address: address, identifier: identifier, name: name,
                         min: 0, max: 1, defaultValue: on ? 1 : 0, unit: .boolean)
    }

    /// The defaults mirror the ones in AIVDSPKernel's constructor.
    static let specs: [AIVParameterSpec] = [
        // Master
        AIVParameterSpec(address: .gain, identifier: "gain", name: "Output Gain",
                         min: 0, max: 1, defaultValue: 1, unit: .linearGain),
        toggle(.bypass, "bypass", "Bypass"),
        toggle(.smartEnable, "smartEnable", "Smart Assist", on: true),

        // Input
        AIVParameterSpec(address: .inputGain, identifier: "inputGain", name: "Input Gain",
                         min: -100, max: 24, defaultValue: 0, unit: .decibels),
        AIVParameterSpec(address: .saturation, identifier: "saturation", name: "Input Colour",
                         min: 0, max: 100, defaultValue: 0, unit: .percent),
        toggle(.phaseInvert, "phaseInvert", "Polarity Invert"),

        // Gate
        toggle(.gateEnable, "gateEnable", "Gate On"),
        AIVParameterSpec(address: .gateThresh, identifier: "gateThresh", name: "Gate Threshold",
                         min: -80, max: 0, defaultValue: -45, unit: .decibels),
        AIVParameterSpec(address: .gateRange, identifier: "gateRange", name: "Gate Range",
                         min: -80, max: 0, defaultValue: -20, unit: .decibels),
        AIVParameterSpec(address: .gateAttack, identifier: "gateAttack", name: "Gate Attack",
                         min: 0.01, max: 100, defaultValue: 1, unit: .milliseconds, logarithmic: true),
        AIVParameterSpec(address: .gateHold, identifier: "gateHold", name: "Gate Hold",
                         min: 0, max: 1000, defaultValue: 150, unit: .milliseconds),
        AIVParameterSpec(address: .gateRelease, identifier: "gateRelease", name: "Gate Release",
                         min: 10, max: 2000, defaultValue: 300, unit: .milliseconds, logarithmic: true),
        AIVParameterSpec(address: .gateHysteresis, identifier: "gateHysteresis", name: "Gate Hysteresis",
                         min: 0, max: 12, defaultValue: 6, unit: .decibels),

        // Auto level
        toggle(.autoLevelEnable, "autoLevelEnable", "Auto Level On"),
        AIVParameterSpec(address: .autoLevelTarget, identifier: "autoLevelTarget", name: "Level Target",
                         min: -60, max: 0, defaultValue: -18, unit: .decibels),
        AIVParameterSpec(address: .autoLevelRange, identifier: "autoLevelRange", name: "Level Range",
                         min: 0, max: 40, defaultValue: 12, unit: .decibels),
        AIVParameterSpec(address: .autoLevelSpeed, identifier: "autoLevelSpeed", name: "Level Speed",
                         min: 0, max: 100, defaultValue: 50, unit: .percent),

        // Pitch
        toggle(.pitchEnable, "pitchEnable", "Pitch On"),
        AIVParameterSpec(address: .pitchAmount, identifier: "pitchAmount", name: "Pitch Shift",
                         min: 0, max: 100, defaultValue: 50, unit: .percent),
        AIVParameterSpec(address: .pitchSpeed, identifier: "pitchSpeed", name: "Pitch Glide",
                         min: 0, max: 100, defaultValue: 20, unit: .percent),

        // De-esser
        toggle(.deesserEnable, "deesserEnable", "De-esser On"),
        AIVParameterSpec(address: .deesserThresh, identifier: "deesserThresh", name: "De-ess Threshold",
                         min: -60, max: 0, defaultValue: -30, unit: .decibels),
        AIVParameterSpec(address: .deesserFreq, identifier: "deesserFreq", name: "De-ess Frequency",
                         min: 2000, max: 10000, defaultValue: 6000, unit: .hertz, logarithmic: true),
        AIVParameterSpec(address: .deesserRatio, identifier: "deesserRatio", name: "De-ess Ratio",
                         min: 1, max: 20, defaultValue: 5, unit: .ratio),
        AIVParameterSpec(address: .deesserRange, identifier: "deesserRange", name: "De-ess Range",
                         min: -24, max: 0, defaultValue: -8, unit: .decibels),

        // Equaliser
        toggle(.eqEnable, "eqEnable", "EQ On"),
        AIVParameterSpec(address: .eqLowCutFreq, identifier: "eqLowCutFreq", name: "Low Cut",
                         min: 20, max: 400, defaultValue: 80, unit: .hertz, logarithmic: true),
        AIVParameterSpec(address: .eqBand1Freq, identifier: "eq1Freq", name: "Low Shelf Frequency",
                         min: 20, max: 20000, defaultValue: 120, unit: .hertz, logarithmic: true),
        AIVParameterSpec(address: .eqBand1Gain, identifier: "eq1Gain", name: "Low Shelf Gain",
                         min: -20, max: 20, defaultValue: 0, unit: .decibels),
        AIVParameterSpec(address: .eqBand1Q, identifier: "eq1Q", name: "Low Shelf Q",
                         min: 0.1, max: 10, defaultValue: 0.707, unit: .generic, logarithmic: true),
        AIVParameterSpec(address: .eqBand2Freq, identifier: "eq2Freq", name: "Mid Frequency",
                         min: 20, max: 20000, defaultValue: 1000, unit: .hertz, logarithmic: true),
        AIVParameterSpec(address: .eqBand2Gain, identifier: "eq2Gain", name: "Mid Gain",
                         min: -20, max: 20, defaultValue: 0, unit: .decibels),
        AIVParameterSpec(address: .eqBand2Q, identifier: "eq2Q", name: "Mid Q",
                         min: 0.1, max: 10, defaultValue: 0.707, unit: .generic, logarithmic: true),
        AIVParameterSpec(address: .eqBand3Freq, identifier: "eq3Freq", name: "High Shelf Frequency",
                         min: 20, max: 20000, defaultValue: 8000, unit: .hertz, logarithmic: true),
        AIVParameterSpec(address: .eqBand3Gain, identifier: "eq3Gain", name: "High Shelf Gain",
                         min: -20, max: 20, defaultValue: 0, unit: .decibels),
        AIVParameterSpec(address: .eqBand3Q, identifier: "eq3Q", name: "High Shelf Q",
                         min: 0.1, max: 10, defaultValue: 0.707, unit: .generic, logarithmic: true),
        AIVParameterSpec(address: .cutoff, identifier: "cutoff", name: "High Cut",
                         min: 20, max: 20000, defaultValue: 20000, unit: .hertz, logarithmic: true),
        AIVParameterSpec(address: .resonance, identifier: "resonance", name: "High Cut Resonance",
                         min: -20, max: 20, defaultValue: 0, unit: .decibels),

        // Compressor
        toggle(.compEnable, "compEnable", "Compressor On"),
        AIVParameterSpec(address: .compThresh, identifier: "compInput", name: "Comp Input",
                         min: -48, max: 12, defaultValue: 0, unit: .decibels),
        AIVParameterSpec(address: .compRatio, identifier: "compRatio", name: "Comp Ratio",
                         min: 1, max: 20, defaultValue: 4, unit: .ratio),
        AIVParameterSpec(address: .compAttack, identifier: "compAttack", name: "Comp Attack",
                         min: 0.1, max: 100, defaultValue: 10, unit: .milliseconds, logarithmic: true),
        AIVParameterSpec(address: .compRelease, identifier: "compRelease", name: "Comp Release",
                         min: 50, max: 1100, defaultValue: 100, unit: .milliseconds, logarithmic: true),
        AIVParameterSpec(address: .compMakeup, identifier: "compMakeup", name: "Comp Make-up",
                         min: 0, max: 24, defaultValue: 0, unit: .decibels),
        toggle(.compAutoMakeup, "compAutoMakeup", "Comp Auto Make-up"),

        // Saturation
        toggle(.satEnable, "satEnable", "Saturation On"),
        AIVParameterSpec(address: .satDrive, identifier: "satDrive", name: "Saturation Drive",
                         min: 0, max: 100, defaultValue: 25, unit: .percent),
        AIVParameterSpec(address: .satType, identifier: "satType", name: "Saturation Type",
                         min: 0, max: 1, defaultValue: 0, unit: .indexed,
                         valueStrings: ["Tape", "Tube"]),

        // Delay
        toggle(.delayEnable, "delayEnable", "Delay On"),
        AIVParameterSpec(address: .delayTime, identifier: "delayTime", name: "Delay Time",
                         min: 0, max: 2, defaultValue: 0.25, unit: .seconds),
        AIVParameterSpec(address: .delayFeedback, identifier: "delayFeedback", name: "Delay Feedback",
                         min: 0, max: 100, defaultValue: 25, unit: .percent),
        AIVParameterSpec(address: .delayMix, identifier: "delayMix", name: "Delay Mix",
                         min: 0, max: 100, defaultValue: 15, unit: .percent),

        // Reverb
        toggle(.reverbEnable, "reverbEnable", "Reverb On"),
        AIVParameterSpec(address: .reverbSize, identifier: "reverbSize", name: "Reverb Size",
                         min: 0, max: 100, defaultValue: 50, unit: .percent),
        AIVParameterSpec(address: .reverbDamp, identifier: "reverbDamp", name: "Reverb Damping",
                         min: 0, max: 100, defaultValue: 50, unit: .percent),
        AIVParameterSpec(address: .reverbMix, identifier: "reverbMix", name: "Reverb Mix",
                         min: 0, max: 100, defaultValue: 20, unit: .percent),

        // Limiter
        toggle(.limiterEnable, "limiterEnable", "Limiter On"),
        AIVParameterSpec(address: .limiterCeiling, identifier: "limiterCeiling", name: "Limiter Ceiling",
                         min: -6, max: 0, defaultValue: -1, unit: .decibels),
        AIVParameterSpec(address: .limiterLookahead, identifier: "limiterLookahead", name: "Limiter Lookahead",
                         min: 0.1, max: 5, defaultValue: 2, unit: .milliseconds)
    ]

    // MARK: - Tree

    let parameterTree: AUParameterTree
    let kernelAdapter: AIVDSPKernelAdapter

    /// Called on the main queue's behalf whenever a change affects the
    /// processing delay or the length of the tail.
    var timingDidChange: (() -> Void)?

    private var byAddress: [AUParameterAddress: AUParameter] = [:]

    init(kernelAdapter: AIVDSPKernelAdapter) {
        self.kernelAdapter = kernelAdapter

        var created: [AUParameter] = []
        for spec in AIVDemoParameters.specs {
            var flags: AudioUnitParameterOptions = [.flag_IsReadable, .flag_IsWritable]
            if spec.logarithmic {
                flags.insert(.flag_DisplayLogarithmic)
            }
            let parameter = AUParameterTree.createParameter(withIdentifier: spec.identifier,
                                                            name: spec.name,
                                                            address: spec.address.rawValue,
                                                            min: spec.min,
                                                            max: spec.max,
                                                            unit: spec.unit,
                                                            unitName: nil,
                                                            flags: flags,
                                                            valueStrings: spec.valueStrings,
                                                            dependentParameters: nil)
            parameter.value = spec.defaultValue
            created.append(parameter)
            byAddress[spec.address.rawValue] = parameter
        }
        parameterTree = AUParameterTree.createTree(withChildren: created)

        let timingAddresses: Set<AUParameterAddress> = [
            AIVParameterAddress.limiterLookahead.rawValue,
            AIVParameterAddress.delayEnable.rawValue,
            AIVParameterAddress.delayTime.rawValue,
            AIVParameterAddress.delayFeedback.rawValue,
            AIVParameterAddress.reverbEnable.rawValue,
            AIVParameterAddress.reverbSize.rawValue
        ]

        parameterTree.implementorValueObserver = { [weak self] param, value in
            kernelAdapter.setParameter(param, value: value)
            if timingAddresses.contains(param.address) {
                self?.timingDidChange?()
            }
        }

        parameterTree.implementorValueProvider = { param in
            return kernelAdapter.value(for: param)
        }

        parameterTree.implementorStringFromValueCallback = { param, value in
            let v = value?.pointee ?? param.value
            return AIVDemoParameters.string(for: param, value: v)
        }

        syncParametersToKernel()
    }

    func parameter(_ address: AIVParameterAddress) -> AUParameter? {
        return byAddress[address.rawValue]
    }

    /// Returns every parameter to its default and then applies `overrides`.
    /// Used by the factory presets.
    func apply(_ overrides: [AIVParameterAddress: AUValue]) {
        for spec in AIVDemoParameters.specs where spec.address != .bypass {
            guard let parameter = byAddress[spec.address.rawValue] else { continue }
            parameter.value = overrides[spec.address] ?? spec.defaultValue
        }
    }

    private func syncParametersToKernel() {
        // Push the table's defaults explicitly: once the value provider is
        // installed, reading a parameter returns the kernel's own value.
        for spec in AIVDemoParameters.specs {
            if let parameter = byAddress[spec.address.rawValue] {
                kernelAdapter.setParameter(parameter, value: spec.defaultValue)
            }
        }
    }

    // MARK: - Display

    /// The text Logic shows for a value in its controls view and automation.
    static func string(for param: AUParameter, value: AUValue) -> String {
        if let strings = param.valueStrings, !strings.isEmpty {
            let index = Swift.max(0, Swift.min(strings.count - 1, Int(value.rounded())))
            return strings[index]
        }
        switch param.unit {
        case .boolean:
            return value > 0.5 ? "On" : "Off"
        case .decibels:
            return String(format: "%+.1f dB", value)
        case .hertz:
            return value >= 1000 ? String(format: "%.2f kHz", value / 1000)
                                 : String(format: "%.0f Hz", value)
        case .milliseconds:
            return value < 10 ? String(format: "%.2f ms", value) : String(format: "%.0f ms", value)
        case .seconds:
            return String(format: "%.0f ms", value * 1000)
        case .percent:
            if param.address == AIVParameterAddress.pitchAmount.rawValue {
                // 0...100 % spans one octave down to one octave up.
                return String(format: "%+.1f st", (value - 50) / 50 * 12)
            }
            return String(format: "%.0f %%", value)
        case .ratio:
            return String(format: "%.1f:1", value)
        case .linearGain:
            return value <= 0.0001 ? "-inf dB" : String(format: "%+.1f dB", 20 * log10(value))
        default:
            return String(format: "%.2f", value)
        }
    }
}
