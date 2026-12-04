/*
See LICENSE folder for this sample’s licensing information.

Abstract:
Adapter object providing a Swift-accessible interface to the filter's underlying
DSP code.
*/

// 1. C++ Standard Library (must be first in Obj-C++ files sometimes)
#import <algorithm>
#import <vector>

// 2. System Frameworks
#import <AVFoundation/AVFoundation.h>
#import <CoreAudioKit/AUViewController.h>

// 3. Project Headers (Obj-C)
#import "AIVDSPKernelAdapter.h"
#import "BufferedAudioBus.hpp"

// 4. Project Headers (C++)
#import "AIVDSPKernel.hpp"

@implementation AIVDSPKernelAdapter {
  // C++ members need to be ivars; they would be copied on access if they were
  // properties.
  AIVDSPKernel _kernel;
  BufferedInputBus _inputBus;
  // Planar scratch space for hosts that hand over an interleaved output
  // buffer. Allocated in allocateRenderResources, never on the render thread.
  std::vector<float> _scratch[2];
}

- (instancetype)init {
  if (self = [super init]) {
    AVAudioFormat *format =
        [[AVAudioFormat alloc] initStandardFormatWithSampleRate:44100
                                                       channels:2];
    // The kernel starts out with its own defaults; the parameter tree pushes
    // the real values in right after it has been created.
    _kernel.initialize((int)format.channelCount, format.sampleRate);

    _inputBus.init(format, 2);
    _outputBus = [[AUAudioUnitBus alloc] initWithFormat:format error:nil];
    _outputBus.maximumChannelCount = 2;
  }
  return self;
}

- (AUAudioUnitBus *)inputBus {
  return _inputBus.bus;
}

- (NSArray<NSNumber *> *)magnitudesForFrequencies:
    (NSArray<NSNumber *> *)frequencies {
  NSMutableArray<NSNumber *> *magnitudes =
      [NSMutableArray arrayWithCapacity:frequencies.count];
  for (NSNumber *frequency in frequencies) {
    [magnitudes addObject:@(_kernel.eqMagnitudeDb(frequency.doubleValue))];
  }
  return magnitudes;
}

- (float)meterValue:(AIVMeter)meter {
  return _kernel.meter((int)meter);
}

- (void)setParameter:(AUParameter *)parameter value:(AUValue)value {
  _kernel.setParameter(parameter.address, value);
}

- (AUValue)valueForParameter:(AUParameter *)parameter {
  return _kernel.getParameter(parameter.address);
}

- (NSTimeInterval)latency {
  const double sampleRate = self.outputBus.format.sampleRate;
  return sampleRate > 0.0 ? _kernel.latencySamples() / sampleRate : 0.0;
}

- (NSTimeInterval)tailTime {
  return _kernel.tailSeconds();
}

- (BOOL)bypassed {
  return _kernel.isBypassed();
}

- (void)setBypassed:(BOOL)bypassed {
  _kernel.setBypass(bypassed);
}

- (AUAudioFrameCount)maximumFramesToRender {
  return _kernel.maximumFramesToRender();
}

- (void)setMaximumFramesToRender:(AUAudioFrameCount)maximumFramesToRender {
  _kernel.setMaximumFramesToRender(maximumFramesToRender);
}

- (void)allocateRenderResources {
  _inputBus.allocateRenderResources(self.maximumFramesToRender);
  for (auto &channel : _scratch) {
    channel.assign(self.maximumFramesToRender, 0.0f);
  }
  _kernel.initialize((int)self.outputBus.format.channelCount,
                     self.outputBus.format.sampleRate);
}

- (void)deallocateRenderResources {
  _inputBus.deallocateRenderResources();
}

- (void)reset {
  // Picked up by the render thread at the start of its next cycle.
  _kernel.reset();
}

#pragma mark - AUAudioUnit (AUAudioUnitImplementation)

// Subclassers must provide a AUInternalRenderBlock (via a getter) to implement
// rendering.
- (AUInternalRenderBlock)internalRenderBlock {
  /*
   Capture in locals to avoid ObjC member lookups. If "self" is captured in
   render, we're doing it wrong.
   */
  AIVDSPKernel *state = &_kernel;
  BufferedInputBus *input = &_inputBus;
  std::vector<float> *scratch = _scratch;

  return ^AUAudioUnitStatus(
      AudioUnitRenderActionFlags *actionFlags, const AudioTimeStamp *timestamp,
      AVAudioFrameCount frameCount, NSInteger outputBusNumber,
      AudioBufferList *outputData, const AURenderEvent *realtimeEventListHead,
      AURenderPullInputBlock pullInputBlock) {
    AudioUnitRenderActionFlags pullFlags = 0;

    if (frameCount > state->maximumFramesToRender()) {
      return kAudioUnitErr_TooManyFramesToProcess;
    }

    AUAudioUnitStatus err =
        input->pullInput(&pullFlags, timestamp, frameCount, 0, pullInputBlock);
    if (err != noErr) {
      return err;
    }

    AudioBufferList *inList = input->mutableAudioBufferList;
    AudioBufferList *outList = outputData;

    // The standard format is planar: one buffer per channel.
    const int channels = std::min<int>((int)inList->mNumberBuffers, 2);
    if (channels < 1) {
      return kAudioUnitErr_FormatNotSupported;
    }

    // A host may pass null output pointers and expect in-place processing.
    if (outList->mBuffers[0].mData == nullptr) {
      for (UInt32 i = 0;
           i < outList->mNumberBuffers && i < inList->mNumberBuffers; ++i) {
        outList->mBuffers[i].mData = inList->mBuffers[i].mData;
      }
    }

    const bool interleavedOut = outList->mNumberBuffers == 1 &&
                                outList->mBuffers[0].mNumberChannels == 2 &&
                                channels == 2;

    float *in[2] = {nullptr, nullptr};
    float *out[2] = {nullptr, nullptr};
    for (int c = 0; c < channels; ++c) {
      in[c] = (float *)inList->mBuffers[c].mData;
      if (interleavedOut) {
        out[c] = scratch[c].data();
      } else if (c < (int)outList->mNumberBuffers) {
        out[c] = (float *)outList->mBuffers[c].mData;
      }
    }
    for (int c = 0; c < channels; ++c) {
      if (in[c] == nullptr || out[c] == nullptr) {
        return kAudioUnitErr_FormatNotSupported;
      }
    }

    // Parameter events are applied at their sample position inside the block.
    state->processWithEvents(in, out, (AUEventSampleTime)timestamp->mSampleTime,
                             frameCount, channels, realtimeEventListHead);

    if (interleavedOut) {
      float *dst = (float *)outList->mBuffers[0].mData;
      const float *l = out[0];
      const float *r = out[1];
      for (AVAudioFrameCount i = 0; i < frameCount; ++i) {
        dst[2 * i] = l[i];
        dst[2 * i + 1] = r[i];
      }
    }

    return noErr;
  };
}

@end
