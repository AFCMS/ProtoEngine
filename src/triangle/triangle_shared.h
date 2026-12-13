#ifndef PROTOENGINE_TRIANGLE_SHARED_H
#define PROTOENGINE_TRIANGLE_SHARED_H

#include "display_output.h"
#include "gt7_shared.h"
#include <NoGraphicsAPIUtility/shader_types.h>

enum class SmaaTexture : uint8 {
  color_linear,
  resolved,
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

struct ModelVertex {
  float4 position;
  float4 base_color;
  float2 uv;
  uint32 texture;
  uint32 padding;
};

struct TriangleFrame {
  float4
      transform;  // Clip-space translation in xy, unjittered UV velocity in zw.
  float4 metrics; // (1 / width, 1 / height, width, height)
  float4 subsample_indices;
  uint32 current_history;
  uint32 previous_history;
  uint32 history_valid;
  uint32 skybox_slot;
  ModelVertex *model_vertices;
  float2 clip_jitter;
  float4
      camera_projection; // (clip scale X, clip scale Y, distance, near plane)
  float4 camera_right;
  float4 camera_down;
  float4 camera_forward;
  uint32 output_slot;
  float exposure_gain;
  OutputEncoding output_encoding;
  DisplayPatch display_patch;
  uint32 output_padding[2];
  Gt7Parameters gt7;
};

#if !defined(__SLANG__)
#include <stddef.h>

static_assert(sizeof(ModelVertex) == 48);
static_assert(offsetof(ModelVertex, texture) == 40);
static_assert(sizeof(TriangleFrame) == 208);
static_assert(offsetof(TriangleFrame, metrics) == 16);
static_assert(offsetof(TriangleFrame, subsample_indices) == 32);
static_assert(offsetof(TriangleFrame, current_history) == 48);
static_assert(offsetof(TriangleFrame, previous_history) == 52);
static_assert(offsetof(TriangleFrame, history_valid) == 56);
static_assert(offsetof(TriangleFrame, skybox_slot) == 60);
static_assert(offsetof(TriangleFrame, model_vertices) == 64);
static_assert(offsetof(TriangleFrame, clip_jitter) == 72);
static_assert(offsetof(TriangleFrame, camera_projection) == 80);
static_assert(offsetof(TriangleFrame, camera_right) == 96);
static_assert(offsetof(TriangleFrame, camera_down) == 112);
static_assert(offsetof(TriangleFrame, camera_forward) == 128);
static_assert(offsetof(TriangleFrame, output_slot) == 144);
static_assert(offsetof(TriangleFrame, exposure_gain) == 148);
static_assert(offsetof(TriangleFrame, output_encoding) == 152);
static_assert(offsetof(TriangleFrame, display_patch) == 156);
static_assert(offsetof(TriangleFrame, gt7) == 176);
#endif

#endif
