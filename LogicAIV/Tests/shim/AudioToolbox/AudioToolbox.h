// Minimal stand-in for <AudioToolbox/AudioToolbox.h> so the DSP kernel can be
// compiled and measured on any machine with a C++ compiler (see run_tests.sh).
// It declares only the handful of types the kernel uses. Not used by Xcode.
#pragma once
#include <cstdint>

typedef uint64_t AUParameterAddress;
typedef float AUValue;
typedef uint32_t AUAudioFrameCount;
typedef int64_t AUEventSampleTime;
typedef long NSInteger;

#define NS_ENUM(type, name) type name; enum : type

enum AURenderEventType : uint8_t {
  AURenderEventParameter = 1,
  AURenderEventParameterRamp = 2,
  AURenderEventMIDI = 8
};

union AURenderEvent;

struct AURenderEventHeader {
  union AURenderEvent *next;
  AUEventSampleTime eventSampleTime;
  AURenderEventType eventType;
  uint8_t reserved;
};

struct AUParameterEvent {
  union AURenderEvent *next;
  AUEventSampleTime eventSampleTime;
  AURenderEventType eventType;
  uint8_t reserved[3];
  AUAudioFrameCount rampDurationSampleFrames;
  AUParameterAddress parameterAddress;
  AUValue value;
};

union AURenderEvent {
  AURenderEventHeader head;
  AUParameterEvent parameter;
};
