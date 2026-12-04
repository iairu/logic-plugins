/*
See LICENSE folder for this sample’s licensing information.

Abstract:
An AUAudioUnit subclass implementing the AIV vocal channel strip.
*/

import Foundation
import AudioToolbox
import AVFoundation
import CoreAudioKit
import AIVFramework

fileprivate extension AUAudioUnitPreset {
    convenience init(number: Int, name: String) {
        self.init()
        self.number = number
        self.name = name
    }
}

public class AIVDemo: AUAudioUnit {

    private let parameters: AIVDemoParameters
    private let kernelAdapter: AIVDSPKernelAdapter

    lazy private var inputBusArray: AUAudioUnitBusArray = {
        AUAudioUnitBusArray(audioUnit: self,
                            busType: .input,
                            busses: [kernelAdapter.inputBus])
    }()

    lazy private var outputBusArray: AUAudioUnitBusArray = {
        AUAudioUnitBusArray(audioUnit: self,
                            busType: .output,
                            busses: [kernelAdapter.outputBus])
    }()

    // The owning view controller
    weak var viewController: AIVDemoViewController?

    /// The filter's input busses
    public override var inputBusses: AUAudioUnitBusArray {
        return inputBusArray
    }

    /// The filter's output busses
    public override var outputBusses: AUAudioUnitBusArray {
        return outputBusArray
    }
    
    /// The tree of parameters provided by this AU.
    public override var parameterTree: AUParameterTree? {
        get { return parameters.parameterTree }
        set { /* The sample doesn't allow this property to be modified. */ }
    }

    public override var factoryPresets: [AUAudioUnitPreset] {
        return AIVDemo.presets.enumerated().map { AUAudioUnitPreset(number: $0.offset, name: $0.element.name) }
    }

    /// Factory presets. Each one starts from the parameter defaults and only
    /// lists what it changes.
    private static let presets: [(name: String, values: [AIVParameterAddress: AUValue])] = [
        // Forward, controlled lead vocal: presence lift, firm compression.
        ("Prominent", [
            .gateEnable: 1, .gateThresh: -50, .gateRange: -12,
            .deesserEnable: 1, .deesserThresh: -32, .deesserRange: -6,
            .eqEnable: 1, .eqLowCutFreq: 90,
            .eqBand1Freq: 180, .eqBand1Gain: -1.5,
            .eqBand2Freq: 3200, .eqBand2Gain: 3, .eqBand2Q: 0.9,
            .eqBand3Freq: 10000, .eqBand3Gain: 2,
            .compEnable: 1, .compThresh: 6, .compRatio: 4, .compAttack: 8, .compRelease: 120,
            .compAutoMakeup: 1,
            .limiterEnable: 1
        ]),
        // Airy and open: high shelf, light compression, a little room.
        ("Bright", [
            .deesserEnable: 1, .deesserThresh: -34, .deesserFreq: 6500, .deesserRange: -9,
            .eqEnable: 1, .eqLowCutFreq: 110,
            .eqBand1Freq: 250, .eqBand1Gain: -2,
            .eqBand2Freq: 4500, .eqBand2Gain: 1.5, .eqBand2Q: 0.7,
            .eqBand3Freq: 9000, .eqBand3Gain: 4.5,
            .compEnable: 1, .compThresh: 3, .compRatio: 3, .compAttack: 15, .compRelease: 150,
            .compAutoMakeup: 1,
            .reverbEnable: 1, .reverbSize: 35, .reverbDamp: 35, .reverbMix: 12,
            .limiterEnable: 1
        ]),
        // Full and smooth: low shelf, softened top, tube drive, slow compression.
        ("Warm", [
            .saturation: 20,
            .eqEnable: 1, .eqLowCutFreq: 60,
            .eqBand1Freq: 160, .eqBand1Gain: 2.5,
            .eqBand2Freq: 2800, .eqBand2Gain: -1.5, .eqBand2Q: 0.8,
            .eqBand3Freq: 7000, .eqBand3Gain: -1.5,
            .cutoff: 14000,
            .compEnable: 1, .compThresh: 4, .compRatio: 3, .compAttack: 25, .compRelease: 250,
            .compAutoMakeup: 1,
            .satEnable: 1, .satDrive: 35, .satType: 1,
            .limiterEnable: 1
        ])
    ]

    private var _currentPreset: AUAudioUnitPreset?
    
    /// The currently selected preset.
    public override var currentPreset: AUAudioUnitPreset? {
        get { return _currentPreset }
        set {
            // If the newValue is nil, return.
            guard let preset = newValue else {
                _currentPreset = nil
                return
            }
            
            // Factory presets need to always have a number >= 0.
            if preset.number >= 0 {
                guard preset.number < AIVDemo.presets.count else { return }
                parameters.apply(AIVDemo.presets[preset.number].values)
                _currentPreset = preset
            }
            // User presets are always negative.
            else {
                // Attempt to restore the archived state for this user preset.
                do {
                    fullStateForDocument = try presetState(for: preset)
                    // Set the currentPreset after we've successfully restored the state.
                    _currentPreset = preset
                } catch {
                    print("Unable to restore set for preset \(preset.name)")
                }
            }
        }
    }
    
    /// Indicates that this Audio Unit supports persisting user presets.
    public override var supportsUserPresets: Bool {
        return true
    }

    public override init(componentDescription: AudioComponentDescription,
                         options: AudioComponentInstantiationOptions = []) throws {

        // Create adapter to communicate to underlying C++ DSP code
        kernelAdapter = AIVDSPKernelAdapter()
        
        // Create the parameter tree and connect it to the kernel
        parameters = AIVDemoParameters(kernelAdapter: kernelAdapter)

        // Init super class
        try super.init(componentDescription: componentDescription, options: options)

        // Log component description values
        log(componentDescription)

        // The plug-in opens neutral (every module off, parameters at their
        // defaults); the factory presets are starting points to pick from.

        // Tell the host when the delay compensation or the tail changes.
        parameters.timingDidChange = { [weak self] in
            DispatchQueue.main.async {
                guard let self = self else { return }
                self.willChangeValue(forKey: "latency")
                self.didChangeValue(forKey: "latency")
                self.willChangeValue(forKey: "tailTime")
                self.didChangeValue(forKey: "tailTime")
            }
        }
    }

    // MARK: - Host integration

    /// Processing delay (oversampling filters and limiter look-ahead), so
    /// Logic can compensate for it.
    public override var latency: TimeInterval {
        return kernelAdapter.latency
    }

    /// How long delay and reverb keep sounding after the input stops.
    public override var tailTime: TimeInterval {
        return kernelAdapter.tailTime
    }

    /// Mono -> mono and stereo -> stereo.
    public override var channelCapabilities: [NSNumber]? {
        return [1, 1, 2, 2]
    }

    /// Logic's plug-in power button: a click-free, latency-matched bypass.
    public override var shouldBypassEffect: Bool {
        get { return kernelAdapter.bypassed }
        set {
            // Through the parameter tree, so the Bypass switch in the UI follows.
            if let parameter = parameters.parameter(.bypass) {
                parameter.value = newValue ? 1 : 0
            } else {
                kernelAdapter.bypassed = newValue
            }
        }
    }

    /// Called by the host on transport jumps: clear all audio history.
    public override func reset() {
        super.reset()
        kernelAdapter.reset()
    }

    /// Latest value of a meter, for the user interface.
    func meterValue(_ meter: AIVMeter) -> Float {
        return kernelAdapter.meterValue(meter)
    }

    private func log(_ acd: AudioComponentDescription) {

        let info = ProcessInfo.processInfo
        print("\nProcess Name: \(info.processName) PID: \(info.processIdentifier)\n")

        let message = """
        AIVDemo (
                  type: \(acd.componentType.stringValue)
               subtype: \(acd.componentSubType.stringValue)
          manufacturer: \(acd.componentManufacturer.stringValue)
                 flags: \(String(format: "%#010x", acd.componentFlags))
        )
        """
        print(message)
    }

    // Gets the magnitudes corresponding to the specified frequencies.
    func magnitudes(forFrequencies frequencies: [Double]) -> [Double] {
        return kernelAdapter.magnitudes(forFrequencies: frequencies as [NSNumber]).map { $0.doubleValue }
    }

    public override var maximumFramesToRender: AUAudioFrameCount {
        get {
            return kernelAdapter.maximumFramesToRender
        }
        set {
            if !renderResourcesAllocated {
                kernelAdapter.maximumFramesToRender = newValue
            }
        }
    }

    public override func allocateRenderResources() throws {
        if kernelAdapter.outputBus.format.channelCount != kernelAdapter.inputBus.format.channelCount {
            throw NSError(domain: NSOSStatusErrorDomain, code: Int(kAudioUnitErr_FailedInitialization), userInfo: nil)
        }
        try super.allocateRenderResources()
        kernelAdapter.allocateRenderResources()
    }

    public override func deallocateRenderResources() {
        super.deallocateRenderResources()
        kernelAdapter.deallocateRenderResources()
    }

    public override var internalRenderBlock: AUInternalRenderBlock {
        return kernelAdapter.internalRenderBlock()
    }

    // Boolean indicating that this AU can process the input audio in-place
    // in the input buffer, without requiring a separate output buffer.
    public override var canProcessInPlace: Bool {
        return true
    }

    // MARK: View Configurations
    public override func supportedViewConfigurations(_ availableViewConfigurations: [AUAudioUnitViewConfiguration]) -> IndexSet {
        var indexSet = IndexSet()

        let min = CGSize(width: 400, height: 100)
        let max = CGSize(width: 1400, height: 900)

        for (index, config) in availableViewConfigurations.enumerated() {

            let size = CGSize(width: config.width, height: config.height)

            if (size.width >= min.width && size.width <= max.width &&
                size.height >= min.height && size.height <= max.height) ||
                size == .zero {

                indexSet.insert(index)
            }
        }
        return indexSet
    }

    public override func select(_ viewConfiguration: AUAudioUnitViewConfiguration) {
        viewController?.selectViewConfiguration(viewConfiguration)
    }
}

extension FourCharCode {
    var stringValue: String {
        let value = CFSwapInt32BigToHost(self)
        let bytes = [0, 8, 16, 24].map { UInt8(value >> $0 & 0x000000FF) }
        guard let result = String(bytes: bytes, encoding: .utf8) else {
            return "fail"
        }
        return result
    }
}
