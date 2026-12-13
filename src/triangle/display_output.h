#ifndef PROTOENGINE_DISPLAY_OUTPUT_H
#define PROTOENGINE_DISPLAY_OUTPUT_H

#include <NoGraphicsAPIUtility/shader_types.h>

// GPU roots use 32-bit enum storage on both shader backends.
// NOLINTNEXTLINE(performance-enum-size)
enum class OutputEncoding : uint32 {
  sdr,
  scrgb,
  hdr10,
};
// NOLINTNEXTLINE(performance-enum-size)
enum class PatchPattern : uint32 {
  none,
  sdr_codes,
  hdr_ramp,
  hdr_single,
};

struct DisplayPatch {
  PatchPattern pattern;
  float nits;
  float coverage; // Fraction of window area, before the output transform.
};

#endif
