/*
See LICENSE folder for this sample’s licensing information.

Abstract:
Parameter addresses, meters, and the adapter object that gives Swift access to
the C++ DSP kernel.
*/

#import <AudioToolbox/AudioToolbox.h>

/// Parameter addresses. These are stored in Logic projects and presets, so an
/// address must never be reused or renumbered: only add new ones at the end.
typedef NS_ENUM(AUParameterAddress, AIVParameterAddress) {
  AIVParameterAddressGain = 0,
  AIVParameterAddressBypass = 1,
  AIVParameterAddressPitchAmount = 2,
  AIVParameterAddressPitchSpeed = 3,

  // Equaliser: band 1 = low shelf, band 2 = bell, band 3 = high shelf.
  AIVParameterAddressEQBand1Freq = 4,
  AIVParameterAddressEQBand1Gain = 5,
  AIVParameterAddressEQBand1Q = 6,
  AIVParameterAddressEQBand2Freq = 7,
  AIVParameterAddressEQBand2Gain = 8,
  AIVParameterAddressEQBand2Q = 9,
  AIVParameterAddressEQBand3Freq = 10,
  AIVParameterAddressEQBand3Gain = 11,
  AIVParameterAddressEQBand3Q = 12,

  // Compressor. The threshold is fixed; address 13 is the input drive.
  AIVParameterAddressCompThresh = 13,
  AIVParameterAddressCompRatio = 14,
  AIVParameterAddressCompAttack = 15,
  AIVParameterAddressCompRelease = 16,
  AIVParameterAddressCompMakeup = 17,

  AIVParameterAddressSatDrive = 18,
  AIVParameterAddressSatType = 19,

  AIVParameterAddressDelayTime = 20,
  AIVParameterAddressDelayFeedback = 21,
  AIVParameterAddressDelayMix = 22,

  AIVParameterAddressReverbSize = 23,
  AIVParameterAddressReverbDamp = 24,
  AIVParameterAddressReverbMix = 25,

  AIVParameterAddressAutoLevelTarget = 26,
  AIVParameterAddressAutoLevelRange = 27,
  AIVParameterAddressAutoLevelSpeed = 28,

  AIVParameterAddressDeesserThresh = 29,
  AIVParameterAddressDeesserFreq = 30,
  AIVParameterAddressDeesserRatio = 31,
  AIVParameterAddressDeesserRange = 32,

  AIVParameterAddressInputGain = 34,
  AIVParameterAddressSaturation = 35,
  AIVParameterAddressPhaseInvert = 36,

  AIVParameterAddressGateThresh = 40,
  AIVParameterAddressGateRange = 41,
  AIVParameterAddressGateAttack = 42,
  AIVParameterAddressGateHold = 43,
  AIVParameterAddressGateRelease = 44,
  AIVParameterAddressGateHysteresis = 45,

  // High cut of the equaliser.
  AIVParameterAddressCutoff = 50,
  AIVParameterAddressResonance = 51,

  AIVParameterAddressLimiterCeiling = 60,
  AIVParameterAddressLimiterLookahead = 61,
  AIVParameterAddressCompAutoMakeup = 62,

  // Module switches.
  AIVParameterAddressGateEnable = 70,
  AIVParameterAddressDeesserEnable = 71,
  AIVParameterAddressEQEnable = 72,
  AIVParameterAddressCompEnable = 73,
  AIVParameterAddressSatEnable = 74,
  AIVParameterAddressDelayEnable = 75,
  AIVParameterAddressReverbEnable = 76,
  AIVParameterAddressPitchEnable = 77,
  AIVParameterAddressLimiterEnable = 78,
  AIVParameterAddressAutoLevelEnable = 79,

  AIVParameterAddressEQLowCutFreq = 80,
  AIVParameterAddressSmartEnable = 81
};

/// Meters published by the render thread for the user interface.
/// Reductions and gains are in dB, peaks are linear (1.0 = 0 dBFS).
typedef NS_ENUM(NSInteger, AIVMeter) {
  AIVMeterInputPeak = 0,
  AIVMeterOutputPeak,
  AIVMeterGateReduction,
  AIVMeterAutoLevelGain,
  AIVMeterDeesserReduction,
  AIVMeterCompReduction,
  AIVMeterLimiterReduction,
  AIVMeterMudCut,
  AIVMeterDriveDamping,
  AIVMeterSmartPad,
  AIVMeterCount
};

#ifdef __OBJC__

NS_ASSUME_NONNULL_BEGIN

@interface AIVDSPKernelAdapter : NSObject

@property(nonatomic) AUAudioFrameCount maximumFramesToRender;
@property(nonatomic, readonly) AUAudioUnitBus *inputBus;
@property(nonatomic, readonly) AUAudioUnitBus *outputBus;

/// Processing delay in seconds, for the host's delay compensation.
@property(nonatomic, readonly) NSTimeInterval latency;
/// How long the delay and reverb ring on after the input stops, in seconds.
@property(nonatomic, readonly) NSTimeInterval tailTime;
/// The Audio Unit's own bypass (Logic's plug-in power button).
@property(nonatomic) BOOL bypassed;

- (void)setParameter:(AUParameter *)parameter value:(AUValue)value;
- (AUValue)valueForParameter:(AUParameter *)parameter;

- (void)allocateRenderResources;
- (void)deallocateRenderResources;
- (void)reset;
- (AUInternalRenderBlock)internalRenderBlock;

/// Equaliser response in dB at each of the given frequencies (Hz).
- (NSArray<NSNumber *> *)magnitudesForFrequencies:
    (NSArray<NSNumber *> *)frequencies;

/// Latest value of a meter; safe to call from the main thread.
- (float)meterValue:(AIVMeter)meter;

@end

NS_ASSUME_NONNULL_END

#endif
