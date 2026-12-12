#ifndef PROTOENGINE_TRIANGLE_SHARED_H
#define PROTOENGINE_TRIANGLE_SHARED_H

#include <NoGraphicsAPIUtility/shader_types.h>

enum class SmaaTexture : uint8 {
  color_linear,
  color_encoded,
  velocity,
  edges,
  weights,
  history_0,
  history_1,
  area,
  search,
  count,
};

enum class SmaaSampler : uint8 { linear_clamp, point_clamp, count };

struct TriangleFrame {
  float4
      transform;  // Clip-space translation in xy, unjittered UV velocity in zw.
  float4 metrics; // (1 / width, 1 / height, width, height)
  float4 subsample_indices;
  uint32 current_history;
  uint32 previous_history;
  uint32 history_valid;
  uint32 padding;
};

#if !defined(__SLANG__)
#include <stddef.h>

static_assert(sizeof(TriangleFrame) == 64);
static_assert(offsetof(TriangleFrame, metrics) == 16);
static_assert(offsetof(TriangleFrame, subsample_indices) == 32);
static_assert(offsetof(TriangleFrame, current_history) == 48);
static_assert(offsetof(TriangleFrame, previous_history) == 52);
static_assert(offsetof(TriangleFrame, history_valid) == 56);
#endif

#endif
