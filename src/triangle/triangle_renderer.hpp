#ifndef PROTOENGINE_TRIANGLE_RENDERER_HPP
#define PROTOENGINE_TRIANGLE_RENDERER_HPP

#include "display_output.h"
#include "gt7_shared.h"

#include <NoGraphicsAPI/NoGraphicsAPI.hpp>
#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

enum class Antialiasing : std::uint8_t { off, smaa1x, smaa_t2x };
enum class FrameStatus : std::uint8_t { submitted, unavailable, error };
enum class Fixture : std::uint8_t { none, hdr_scene, sdr_patches, hdr_patches };

const char *aa_name(Antialiasing mode);
const char *output_name(OutputEncoding encoding);

class TriangleRenderer {
public:
  struct OrbitDelta {
    float yaw;
    float pitch;
  };

  explicit TriangleRenderer(Antialiasing antialiasing, Fixture fixture = {},
                            float exposure_ev = 0.0F)
      : antialiasing_(antialiasing), fixture_(fixture),
        exposure_ev_(exposure_ev) {}
  TriangleRenderer(const TriangleRenderer &) = delete;
  TriangleRenderer &operator=(const TriangleRenderer &) = delete;
  ~TriangleRenderer();

  bool initialize(const gpu::DeviceDesc &desc, const char *model_path);
  FrameStatus draw_frame(float offset_uv,
                         std::chrono::duration<float> frame_interval,
                         DisplayPatch patch = {});
  gpu::Error configure_output(OutputEncoding requested, float peak_nits);
  OutputEncoding output_encoding() const;
  bool run_hdr_probe(const char *capture_prefix);
  void orbit_camera(OrbitDelta delta);
  void reset_history();
  const char *device_name() const;

private:
  struct Image {
    gpu::TextureHeap heap{};
    gpu::Texture *texture = nullptr;
    gpu::RenderView *view = nullptr;

    bool create(gpu::Device *device, const gpu::TextureDesc &desc);
    void destroy();
  };

  struct FrameSlot {
    gpu::CommandPool *commands = nullptr;
    gpu::GpuHeap root{};
  };

  struct FrameSample {
    float offset_uv = 0.0F;
    std::chrono::duration<float> interval{};
    bool jitter = true;
    DisplayPatch patch{};
  };

  struct OutputTarget {
    gpu::RenderView *view;
    gpu::Format format;
    OutputEncoding encoding = OutputEncoding::sdr;
  };

  static constexpr auto scene_format = gpu::Format::rgba16_float;
  static constexpr auto capture_format = gpu::Format::rgba8_srgb;

  bool create_pipelines(gpu::Format output_format, bool offscreen);
  bool prepare_output_pipeline(gpu::Format format);
  bool verify_gt7();
  bool verify_hdr_outputs(const char *capture_prefix);
  bool upload_model(const char *path);
  bool upload_skybox();
  void finish_upload(gpu::CommandBuffer *commands);
  bool upload_lookup_textures();
  bool resize_targets(gpu::CommandBuffer *commands, gpu::uint32x2 extent);
  void destroy_targets();
  void update_camera(float elapsed_seconds);
  void draw_scene(gpu::CommandBuffer *commands, const void *root) const;
  void draw_smaa(gpu::CommandBuffer *commands, const void *root) const;
  void record_frame(gpu::CommandBuffer *commands, const FrameSlot &slot,
                    const FrameSample &sample, OutputTarget output,
                    gpu::RenderView *display_linear = nullptr);
  void advance_history(float offset_uv);
  void present(gpu::CommandBuffer *commands);

  Antialiasing antialiasing_;
  Fixture fixture_;
  float exposure_ev_;
  float exposure_gain_ = 1.0F;
  Gt7Parameters gt7_sdr_{};
  Gt7Parameters gt7_hdr_{};
  gpu::Format sdr_format_ = gpu::Format::undefined;
  gpu::Format surface_format_ = gpu::Format::undefined;
  gpu::ColorSpace surface_space_ = gpu::ColorSpace::srgb;
  gpu::Device *device_ = nullptr;
  gpu::TimelinePoint completion_{};
  std::array<FrameSlot, 2> frames_{};
  gpu::PSO *scene_pso_ = nullptr;
  gpu::PSO *skybox_pso_ = nullptr;
  gpu::PSO *edge_pso_ = nullptr;
  gpu::PSO *weights_pso_ = nullptr;
  gpu::PSO *neighborhood_pso_ = nullptr;
  gpu::PSO *resolve_pso_ = nullptr;
  std::array<gpu::PSO *, static_cast<size_t>(gpu::Format::undefined)>
      output_pipelines_{};
  gpu::PSO *gt7_probe_pso_ = nullptr;
  gpu::TextureDescriptorHeap *textures_ = nullptr;
  gpu::SamplerDescriptorHeap *samplers_ = nullptr;

  gpu::GpuHeap model_vertices_{};
  gpu::GpuHeap model_indices_{};
  gpu::uint32 model_index_count_ = 0;
  gpu::TextureDescriptorHeap *model_textures_ = nullptr;
  gpu::SamplerDescriptorHeap *model_samplers_ = nullptr;
  float camera_yaw_ = 0.78539816F;
  float camera_pitch_ = 0.22F; // Show the top of the model and the horizon.
  float target_yaw_ = camera_yaw_;
  float target_pitch_ = camera_pitch_;
  std::vector<Image> base_colors_;
  Image skybox_;
  Image depth_;
  Image area_;
  Image search_;
  Image color_;
  Image resolved_;
  Image velocity_;
  Image edges_;
  Image weights_;
  std::array<Image, 2> history_;
  gpu::Format edge_format_ = gpu::Format::rg8_unorm;
  gpu::uint32x2 extent_{};
  unsigned phase_ = 0;
  bool history_valid_ = false;
  float previous_offset_uv_ = 0.0F;
};

#endif
