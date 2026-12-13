#ifndef PROTOENGINE_GT7_SHARED_H
#define PROTOENGINE_GT7_SHARED_H

#include <NoGraphicsAPIUtility/shader_types.h>

struct Gt7Parameters {
  float peak; // Linear BT.2020, in 100-nit units.
  float peak_ictcp;
  float output_scale; // .4 for reference SDR, 1 for linear HDR.
  float shoulder_start;
  float shoulder_a;
  float shoulder_b;
  float shoulder_c;
  float padding;
};

struct Gt7ProbeSample {
  float4 exposed_bt2020;
  Gt7Parameters parameters;
};

struct Gt7ProbeRoot {
  Gt7ProbeSample *samples;
  float4 *mapped;
  uint32 count;
  uint32 padding[3];
};

#if !defined(__SLANG__)
#include <stddef.h>

static_assert(sizeof(Gt7Parameters) == 32);
static_assert(offsetof(Gt7Parameters, shoulder_a) == 16);
static_assert(sizeof(Gt7ProbeSample) == 48);
static_assert(offsetof(Gt7ProbeSample, parameters) == 16);
static_assert(sizeof(Gt7ProbeRoot) == 32);
static_assert(offsetof(Gt7ProbeRoot, count) == 16);
#endif

#endif
