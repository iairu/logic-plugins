import SwiftUI
import CoreAudioKit
import AIVFramework

/// A snapshot of the kernel's meters. Reductions are in dB (0 or negative),
/// the auto-level gain is in dB (either sign), peaks are in dBFS.
public struct AIVMeterValues: Equatable {
    var inputPeakDb: Double = -120
    var outputPeakDb: Double = -120
    var gateReduction: Double = 0
    var autoLevelGain: Double = 0
    var deesserReduction: Double = 0
    var compReduction: Double = 0
    var limiterReduction: Double = 0
    var mudCut: Double = 0
    var driveDamping: Double = 0
    var smartPad: Double = 0
}

/// Mirrors the audio unit's parameters for SwiftUI.
///
/// Every published property is tied to one parameter address. Changes made in
/// the UI are written to the parameter tree; changes coming from the host
/// (automation, presets, Logic's controls view) are written back here.
public class AudioUnitViewModel: ObservableObject {
    @Published var gain: Double = 1.0 { didSet { push(.gain, gain) } }
    @Published var bypass: Double = 0.0 { didSet { push(.bypass, bypass) } }
    @Published var inputGain: Double = 0.0 { didSet { push(.inputGain, inputGain) } }
    @Published var saturation: Double = 0.0 { didSet { push(.saturation, saturation) } }
    @Published var phaseInvert: Double = 0.0 { didSet { push(.phaseInvert, phaseInvert) } }
    @Published var autoLevelTarget: Double = -18 { didSet { push(.autoLevelTarget, autoLevelTarget) } }
    @Published var autoLevelRange: Double = 12 { didSet { push(.autoLevelRange, autoLevelRange) } }
    @Published var autoLevelSpeed: Double = 50 { didSet { push(.autoLevelSpeed, autoLevelSpeed) } }
    @Published var pitchAmount: Double = 50 { didSet { push(.pitchAmount, pitchAmount) } }
    @Published var pitchSpeed: Double = 20 { didSet { push(.pitchSpeed, pitchSpeed) } }
    @Published var deesserThresh: Double = -30 { didSet { push(.deesserThresh, deesserThresh) } }
    @Published var deesserFreq: Double = 6000 { didSet { push(.deesserFreq, deesserFreq) } }
    @Published var deesserRatio: Double = 5 { didSet { push(.deesserRatio, deesserRatio) } }
    @Published var deesserRange: Double = -8 { didSet { push(.deesserRange, deesserRange) } }
    @Published var gateThresh: Double = -45 { didSet { push(.gateThresh, gateThresh) } }
    @Published var gateRange: Double = -20 { didSet { push(.gateRange, gateRange) } }
    @Published var gateAttack: Double = 1 { didSet { push(.gateAttack, gateAttack) } }
    @Published var gateHold: Double = 150 { didSet { push(.gateHold, gateHold) } }
    @Published var gateRelease: Double = 300 { didSet { push(.gateRelease, gateRelease) } }
    @Published var gateHysteresis: Double = 6 { didSet { push(.gateHysteresis, gateHysteresis) } }
    @Published var eqLowCut: Double = 80 { didSet { push(.eqLowCutFreq, eqLowCut) } }
    @Published var eq1Freq: Double = 120 { didSet { push(.eqBand1Freq, eq1Freq) } }
    @Published var eq1Gain: Double = 0 { didSet { push(.eqBand1Gain, eq1Gain) } }
    @Published var eq1Q: Double = 0.707 { didSet { push(.eqBand1Q, eq1Q) } }
    @Published var eq2Freq: Double = 1000 { didSet { push(.eqBand2Freq, eq2Freq) } }
    @Published var eq2Gain: Double = 0 { didSet { push(.eqBand2Gain, eq2Gain) } }
    @Published var eq2Q: Double = 0.707 { didSet { push(.eqBand2Q, eq2Q) } }
    @Published var eq3Freq: Double = 8000 { didSet { push(.eqBand3Freq, eq3Freq) } }
    @Published var eq3Gain: Double = 0 { didSet { push(.eqBand3Gain, eq3Gain) } }
    @Published var eq3Q: Double = 0.707 { didSet { push(.eqBand3Q, eq3Q) } }
    @Published var cutoff: Double = 20000 { didSet { push(.cutoff, cutoff) } }
    @Published var resonance: Double = 0 { didSet { push(.resonance, resonance) } }
    @Published var compInput: Double = 0 { didSet { push(.compThresh, compInput) } }
    @Published var compRatio: Double = 4 { didSet { push(.compRatio, compRatio) } }
    @Published var compAttack: Double = 10 { didSet { push(.compAttack, compAttack) } }
    @Published var compRelease: Double = 100 { didSet { push(.compRelease, compRelease) } }
    @Published var compMakeup: Double = 0 { didSet { push(.compMakeup, compMakeup) } }
    @Published var limiterCeiling: Double = -1.0 { didSet { push(.limiterCeiling, limiterCeiling) } }
    @Published var limiterLookahead: Double = 2.0 { didSet { push(.limiterLookahead, limiterLookahead) } }
    @Published var satDrive: Double = 25 { didSet { push(.satDrive, satDrive) } }
    @Published var satType: Double = 0 { didSet { push(.satType, satType) } }
    @Published var delayTime: Double = 0.25 { didSet { push(.delayTime, delayTime) } }
    @Published var delayFeedback: Double = 25 { didSet { push(.delayFeedback, delayFeedback) } }
    @Published var delayMix: Double = 15 { didSet { push(.delayMix, delayMix) } }
    @Published var reverbSize: Double = 50 { didSet { push(.reverbSize, reverbSize) } }
    @Published var reverbDamp: Double = 50 { didSet { push(.reverbDamp, reverbDamp) } }
    @Published var reverbMix: Double = 20 { didSet { push(.reverbMix, reverbMix) } }

    @Published var gateEnable: Bool = false { didSet { push(.gateEnable, gateEnable ? 1 : 0) } }
    @Published var autoLevelEnable: Bool = false { didSet { push(.autoLevelEnable, autoLevelEnable ? 1 : 0) } }
    @Published var pitchEnable: Bool = false { didSet { push(.pitchEnable, pitchEnable ? 1 : 0) } }
    @Published var deesserEnable: Bool = false { didSet { push(.deesserEnable, deesserEnable ? 1 : 0) } }
    @Published var eqEnable: Bool = false { didSet { push(.eqEnable, eqEnable ? 1 : 0) } }
    @Published var compEnable: Bool = false { didSet { push(.compEnable, compEnable ? 1 : 0) } }
    @Published var compAutoMakeup: Bool = false { didSet { push(.compAutoMakeup, compAutoMakeup ? 1 : 0) } }
    @Published var satEnable: Bool = false { didSet { push(.satEnable, satEnable ? 1 : 0) } }
    @Published var delayEnable: Bool = false { didSet { push(.delayEnable, delayEnable ? 1 : 0) } }
    @Published var reverbEnable: Bool = false { didSet { push(.reverbEnable, reverbEnable ? 1 : 0) } }
    @Published var limiterEnable: Bool = false { didSet { push(.limiterEnable, limiterEnable ? 1 : 0) } }
    @Published var smartEnable: Bool = true { didSet { push(.smartEnable, smartEnable ? 1 : 0) } }

    /// Live meters, refreshed 30 times a second while the view is on screen.
    @Published var meters = AIVMeterValues()

    private typealias DoublePath = ReferenceWritableKeyPath<AudioUnitViewModel, Double>
    private typealias BoolPath = ReferenceWritableKeyPath<AudioUnitViewModel, Bool>

    private static let doublePaths: [(AIVParameterAddress, DoublePath)] = [
        (.gain, \.gain),
        (.bypass, \.bypass),
        (.inputGain, \.inputGain),
        (.saturation, \.saturation),
        (.phaseInvert, \.phaseInvert),
        (.autoLevelTarget, \.autoLevelTarget),
        (.autoLevelRange, \.autoLevelRange),
        (.autoLevelSpeed, \.autoLevelSpeed),
        (.pitchAmount, \.pitchAmount),
        (.pitchSpeed, \.pitchSpeed),
        (.deesserThresh, \.deesserThresh),
        (.deesserFreq, \.deesserFreq),
        (.deesserRatio, \.deesserRatio),
        (.deesserRange, \.deesserRange),
        (.gateThresh, \.gateThresh),
        (.gateRange, \.gateRange),
        (.gateAttack, \.gateAttack),
        (.gateHold, \.gateHold),
        (.gateRelease, \.gateRelease),
        (.gateHysteresis, \.gateHysteresis),
        (.eqLowCutFreq, \.eqLowCut),
        (.eqBand1Freq, \.eq1Freq),
        (.eqBand1Gain, \.eq1Gain),
        (.eqBand1Q, \.eq1Q),
        (.eqBand2Freq, \.eq2Freq),
        (.eqBand2Gain, \.eq2Gain),
        (.eqBand2Q, \.eq2Q),
        (.eqBand3Freq, \.eq3Freq),
        (.eqBand3Gain, \.eq3Gain),
        (.eqBand3Q, \.eq3Q),
        (.cutoff, \.cutoff),
        (.resonance, \.resonance),
        (.compThresh, \.compInput),
        (.compRatio, \.compRatio),
        (.compAttack, \.compAttack),
        (.compRelease, \.compRelease),
        (.compMakeup, \.compMakeup),
        (.limiterCeiling, \.limiterCeiling),
        (.limiterLookahead, \.limiterLookahead),
        (.satDrive, \.satDrive),
        (.satType, \.satType),
        (.delayTime, \.delayTime),
        (.delayFeedback, \.delayFeedback),
        (.delayMix, \.delayMix),
        (.reverbSize, \.reverbSize),
        (.reverbDamp, \.reverbDamp),
        (.reverbMix, \.reverbMix)
    ]

    private static let boolPaths: [(AIVParameterAddress, BoolPath)] = [
        (.gateEnable, \.gateEnable),
        (.autoLevelEnable, \.autoLevelEnable),
        (.pitchEnable, \.pitchEnable),
        (.deesserEnable, \.deesserEnable),
        (.eqEnable, \.eqEnable),
        (.compEnable, \.compEnable),
        (.compAutoMakeup, \.compAutoMakeup),
        (.satEnable, \.satEnable),
        (.delayEnable, \.delayEnable),
        (.reverbEnable, \.reverbEnable),
        (.limiterEnable, \.limiterEnable),
        (.smartEnable, \.smartEnable)
    ]

    private var parameters: [AUParameterAddress: AUParameter] = [:]
    private var doubleByAddress: [AUParameterAddress: DoublePath] = [:]
    private var boolByAddress: [AUParameterAddress: BoolPath] = [:]

    private var observerToken: AUParameterObserverToken?
    private var paramTree: AUParameterTree?
    private weak var audioUnit: AIVDemo?
    private var meterTimer: Timer?
    private var eqCache: [Double] = []
    private var eqCacheSettings: [Double] = []

    public init() {
        for (address, path) in AudioUnitViewModel.doublePaths {
            doubleByAddress[address.rawValue] = path
        }
        for (address, path) in AudioUnitViewModel.boolPaths {
            boolByAddress[address.rawValue] = path
        }
    }

    deinit {
        meterTimer?.invalidate()
        if let token = observerToken, let tree = paramTree {
            tree.removeParameterObserver(token)
        }
    }

    // MARK: - Connection

    func connect(audioUnit: AIVDemo) {
        // Clean up the old observer when re-connecting.
        if let token = observerToken, let tree = paramTree {
            tree.removeParameterObserver(token)
        }
        observerToken = nil
        parameters.removeAll()

        guard let tree = audioUnit.parameterTree else { return }
        self.paramTree = tree
        self.audioUnit = audioUnit

        // Take over the current values before any of ours can be written.
        for (address, path) in AudioUnitViewModel.doublePaths {
            if let parameter = tree.parameter(withAddress: address.rawValue) {
                self[keyPath: path] = Double(parameter.value)
            }
        }
        for (address, path) in AudioUnitViewModel.boolPaths {
            if let parameter = tree.parameter(withAddress: address.rawValue) {
                self[keyPath: path] = parameter.value > 0.5
            }
        }
        for parameter in tree.allParameters {
            parameters[parameter.address] = parameter
        }

        observerToken = tree.token(byAddingParameterObserver: { [weak self] address, value in
            DispatchQueue.main.async {
                self?.updateFromHost(address: address, value: value)
            }
        })

        startMeters()
    }

    /// Stops the meter timer; call when the view goes away.
    func disconnectMeters() {
        meterTimer?.invalidate()
        meterTimer = nil
    }

    func startMeters() {
        guard meterTimer == nil, audioUnit != nil else { return }
        let timer = Timer(timeInterval: 1.0 / 30.0, repeats: true) { [weak self] _ in
            self?.pollMeters()
        }
        // .common keeps the meters moving while a knob is being dragged.
        RunLoop.main.add(timer, forMode: .common)
        meterTimer = timer
    }

    // MARK: - Parameter plumbing

    private func push(_ address: AIVParameterAddress, _ value: Double) {
        guard let parameter = parameters[address.rawValue] else { return }
        let clamped = Swift.min(Swift.max(AUValue(value), parameter.minValue), parameter.maxValue)
        // Nothing to do when the value came from the parameter itself.
        guard parameter.value != clamped else { return }
        parameter.setValue(clamped, originator: observerToken)
    }

    private func updateFromHost(address: AUParameterAddress, value: AUValue) {
        if let path = doubleByAddress[address] {
            if self[keyPath: path] != Double(value) {
                self[keyPath: path] = Double(value)
            }
        } else if let path = boolByAddress[address] {
            let on = value > 0.5
            if self[keyPath: path] != on {
                self[keyPath: path] = on
            }
        }
    }

    /// The parameter's full range as declared in the parameter tree.
    func range(_ address: AIVParameterAddress) -> ClosedRange<Double>? {
        guard let parameter = parameters[address.rawValue] else { return nil }
        return Double(parameter.minValue)...Double(parameter.maxValue)
    }

    // MARK: - Equaliser display

    /// The equaliser's response in dB at the given frequencies, straight from
    /// the kernel's own filter design.
    func eqResponse(at frequencies: [Double]) -> [Double] {
        guard let audioUnit = audioUnit else {
            return [Double](repeating: 0, count: frequencies.count)
        }
        // The meters redraw the views 30 times a second; only ask the kernel
        // again when an equaliser setting has actually changed.
        let settings = [eqLowCut, eq1Freq, eq1Gain, eq1Q, eq2Freq, eq2Gain, eq2Q,
                        eq3Freq, eq3Gain, eq3Q, cutoff, resonance]
        if settings == eqCacheSettings && eqCache.count == frequencies.count {
            return eqCache
        }
        eqCache = audioUnit.magnitudes(forFrequencies: frequencies)
        eqCacheSettings = settings
        return eqCache
    }

    // MARK: - Meters

    private func pollMeters() {
        guard let audioUnit = audioUnit else { return }
        func db(_ linear: Float) -> Double {
            return linear > 1.0e-6 ? 20 * log10(Double(linear)) : -120
        }
        var next = AIVMeterValues()
        next.inputPeakDb = db(audioUnit.meterValue(.inputPeak))
        next.outputPeakDb = db(audioUnit.meterValue(.outputPeak))
        next.gateReduction = Double(audioUnit.meterValue(.gateReduction))
        next.autoLevelGain = Double(audioUnit.meterValue(.autoLevelGain))
        next.deesserReduction = Double(audioUnit.meterValue(.deesserReduction))
        next.compReduction = Double(audioUnit.meterValue(.compReduction))
        next.limiterReduction = Double(audioUnit.meterValue(.limiterReduction))
        next.mudCut = Double(audioUnit.meterValue(.mudCut))
        next.driveDamping = Double(audioUnit.meterValue(.driveDamping))
        next.smartPad = Double(audioUnit.meterValue(.smartPad))
        if next != meters {
            meters = next
        }
    }
}
