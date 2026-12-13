#ifndef PROTOENGINE_TRIANGLE_RENDERER_HPP
#define PROTOENGINE_TRIANGLE_RENDERER_HPP

#include <NoGraphicsAPI/NoGraphicsAPI.hpp>
#include <array>
#include <cstdint>
#include <vector>

enum class Antialiasing : std::uint8_t { off, smaa1x, smaa_t2x };
enum class FrameStatus : std::uint8_t { submitted, unavailable, error };

class TriangleRenderer {
public:
  explicit TriangleRenderer(Antialiasing antialiasing)
      : antialiasing_(antialiasing) {}
  TriangleRenderer(const TriangleRenderer &) = delete;
  TriangleRenderer &operator=(const TriangleRenderer &) = delete;
  ~TriangleRenderer();

  bool initialize(const gpu::DeviceDesc &desc, const char *model_path);
  FrameStatus draw_frame(float offset_uv, float elapsed_seconds);
  void orbit_camera(float yaw_delta, float pitch_delta);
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

  bool create_pipelines(gpu::Format output_format);
  bool upload_model(const char *path);
  bool upload_skybox();
  void finish_upload(gpu::CommandBuffer *commands);
  bool upload_lookup_textures();
  bool resize_targets(gpu::CommandBuffer *commands, gpu::uint32x2 extent);
  void destroy_targets();
  void update_camera(float elapsed_seconds);
  void draw_scene(gpu::CommandBuffer *commands, const void *root,
                  gpu::RenderView *output) const;
  void draw_smaa(gpu::CommandBuffer *commands, const void *root,
                 gpu::RenderView *output) const;
  void present(gpu::CommandBuffer *commands);

  Antialiasing antialiasing_;
  gpu::Device *device_ = nullptr;
  gpu::TimelinePoint completion_{};
  std::array<FrameSlot, 2> frames_{};
  gpu::PSO *scene_pso_ = nullptr;
  gpu::PSO *skybox_pso_ = nullptr;
  gpu::PSO *edge_pso_ = nullptr;
  gpu::PSO *weights_pso_ = nullptr;
  gpu::PSO *neighborhood_pso_ = nullptr;
  gpu::PSO *resolve_pso_ = nullptr;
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
