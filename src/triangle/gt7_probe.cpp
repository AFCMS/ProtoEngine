#include "gt7.hpp"
#include "triangle_renderer.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace {

constexpr std::array reference_input{float4{0.5F, 1.23F, 0.75F, 0},
                                     float4{12.3F, 34.3F, 56.9F, 0},
                                     float4{1504.7F, 64.51F, 0.5F, 0}};
// Polyphony v1.0 output, before gamut conversion or encoding.
constexpr std::array reference_output{
    std::array{float3{0.1996225F, 0.4907030F, 0.2995678F}, float3{1, 1, 1},
               float3{1, 1, 0.7387512F}},
    std::array{float3{0.4998232F, 1.2300007F, 0.7499952F}, float3{10, 10, 10},
               float3{10, 10, 6.7067475F}},
    std::array{float3{0.4998232F, 1.2300007F, 0.7499952F},
               float3{11.3541918F, 30.0719719F, 40},
               float3{40, 40, 23.8477116F}},
    std::array{float3{0.4998232F, 1.2300007F, 0.7499952F},
               float3{12.2778416F, 34.2405090F, 56.3958817F},
               float3{91.7267075F, 68.0243073F, 42.5751343F}},
};

float3 rgb(float4 pixel) { return {pixel.x, pixel.y, pixel.z}; }

bool close_to(float3 actual, float3 expected, float tolerance) {
  for (size_t channel = 0; channel < 3; ++channel)
    if (!(std::abs(actual[channel] - expected[channel]) <=
          tolerance * std::max(1.0F, std::abs(expected[channel]))))
      return false;
  return true;
}

float fade_boundary(float intensity) {
  // Solve I(exposure * [1,.2,.02]) = intensity. Do not clamp PQ to 1:
  // the upper fade boundary for bright targets can sit above 10,000 nits.
  constexpr auto code = [](double value) {
    const double n = std::pow(value / 100.0, 2610.0 / 16384.0);
    return std::pow((3424.0 / 4096.0 + 2413.0 / 128.0 * n) /
                        (1.0 + 2392.0 / 128.0 * n),
                    2523.0 / 32.0);
  };
  constexpr double l = (1688.0 + 2146.0 * 0.2 + 262.0 * 0.02) / 4096.0;
  constexpr double m = (683.0 + 2951.0 * 0.2 + 462.0 * 0.02) / 4096.0;
  double low = 0.0;
  double high = 1.0e6;
  for (int step = 0; step < 48; ++step) {
    const double mid = (low + high) * 0.5;
    if (0.5 * (code(l * mid) + code(m * mid)) < intensity)
      low = mid;
    else
      high = mid;
  }
  return static_cast<float>((low + high) * 0.5);
}

} // namespace

bool TriangleRenderer::verify_gt7() {
  const float3 white{1, 1, 1};
  const float3 in_gamut{0.25F, 0.5F, 0.75F};
  // The outlier hits the zero red boundary without changing BT.709 Y.
  if (!close_to(gt7::bt709_to_bt2020(white), white, 1.0e-6F) ||
      !close_to(gt7::bt2020_to_bt709(gt7::bt709_to_bt2020(in_gamut)), in_gamut,
                1.0e-6F) ||
      !close_to(gt7::fit_sdr_gamut(in_gamut), in_gamut, 1.0e-6F) ||
      !close_to(gt7::fit_sdr_gamut({-0.2F, 0.4F, 1.3F}),
                {0, 0.37669836F, 0.94174589F}, 1.0e-6F)) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                 "GT7 SDR color conversion or gamut fit failed");
    return false;
  }

  const std::array profiles{gt7_sdr_, gt7::hdr_parameters(1000),
                            gt7::hdr_parameters(4000),
                            gt7::hdr_parameters(10000)};
  constexpr int gray_samples = 81;
  std::array<size_t, profiles.size()> gray_ramps{};
  std::vector<Gt7ProbeSample> samples;
  for (size_t profile = 0; profile < profiles.size(); ++profile) {
    const auto &p = profiles[profile];
    for (size_t index = 0; index < reference_input.size(); ++index) {
      if (!close_to(gt7::map(rgb(reference_input[index]), p),
                    reference_output[profile][index], 6.0e-5F)) {
        SDL_LogError(
            SDL_LOG_CATEGORY_RENDER,
            "GT7 CPU oracle disagrees with Polyphony (profile %zu, sample %zu)",
            profile, index);
        return false;
      }
      samples.push_back({reference_input[index], p});
    }

    gray_ramps[profile] = samples.size();
    samples.push_back({{0, 0, 0, 0}, p});
    for (int i = 1; i < gray_samples; ++i) {
      const float x = std::exp2(-24.0F + 0.45F * static_cast<float>(i));
      samples.push_back({{x, x, x, 0}, p});
    }
    for (float scale : {0.999F, 1.0F, 1.001F}) {
      for (float junction : {0.538F, p.shoulder_start, p.peak}) {
        const float x = junction * scale;
        samples.push_back({{x, x, x, 0}, p});
      }
      for (float fade : {0.98F, 1.16F}) {
        const float x = fade_boundary(p.peak_ictcp * fade) * scale;
        samples.push_back({{x, 0.2F * x, 0.02F * x, 0}, p});
      }
    }
    samples.push_back({{12, 0, 0, 0}, p});
    samples.push_back({{0, 12, 0, 0}, p});
    samples.push_back({{0, 0, 12, 0}, p});
  }
  // In addition to reference inputs in its defined domain, check our adapter.
  const size_t invalid_start = samples.size();
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  samples.push_back({{-1, 0.5F, -2, 0}, gt7_sdr_});
  samples.push_back({{nan, 0.5F, inf, 0}, gt7_sdr_});

  struct Buffers {
    gpu::GpuHeap samples;
    gpu::GpuHeap mapped;
    ~Buffers() {
      gpu::destroy_gpu_heap(samples);
      gpu::destroy_gpu_heap(mapped);
    }
  } buffers{
      gpu::create_gpu_heap(device_, samples.size() * sizeof(Gt7ProbeSample)),
      gpu::create_gpu_heap(device_, samples.size() * sizeof(float4),
                           gpu::MemoryType::readback)};
  if (!buffers.samples.range.cpu || !buffers.mapped.range.cpu) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                 "Could not allocate GT7 probe buffers");
    return false;
  }
  std::memcpy(buffers.samples.range.cpu, samples.data(),
              buffers.samples.range.size);
  const Gt7ProbeRoot root{
      .samples = reinterpret_cast<Gt7ProbeSample *>(buffers.samples.range.gpu),
      .mapped = reinterpret_cast<float4 *>(buffers.mapped.range.gpu),
      .count = static_cast<uint32>(samples.size()),
  };
  const auto &slot = frames_.front();
  std::memcpy(slot.root.range.cpu, &root, sizeof(root));
  auto *commands = gpu::begin_commands(slot.commands);
  gpu::bind_pso(commands, gt7_probe_pso_);
  constexpr uint32 group_width = 64; // Matches gt7Probe.
  gpu::dispatch(commands, slot.root.range.gpu,
                {(root.count + group_width - 1) / group_width, 1, 1});
  gpu::barrier(commands, gpu::Stage::compute, gpu::Access::shader_write,
               gpu::Stage::host, gpu::Access::host_read);
  gpu::end_commands(commands);
  ++completion_.value;
  gpu::submit(device_, {.commands = {commands}, .completion = completion_});
  gpu::wait_timeline(completion_);
  gpu::reset_command_pool(slot.commands);

  std::vector<float4> mapped(samples.size());
  std::memcpy(mapped.data(), buffers.mapped.range.cpu,
              buffers.mapped.range.size);
  // The upstream float32 oracle loses precision in a subtraction of nearly
  // equal log2 terms. Reserve a small linear tolerance; the separate display
  // probe requires at most one encoded sRGB code after gamut fitting.
  constexpr float gpu_tolerance = 8.0e-4F;
  for (size_t index = 0; index < samples.size(); ++index) {
    const auto &sample = samples[index];
    const auto expected =
        index < invalid_start
            ? gt7::map(rgb(sample.exposed_bt2020), sample.parameters)
            : gt7::map({0, 0.5F, 0}, sample.parameters);
    const auto actual = mapped[index];
    if (!close_to(rgb(actual), expected, gpu_tolerance)) {
      SDL_LogError(
          SDL_LOG_CATEGORY_RENDER,
          "GT7 sample %zu: GPU (%.6f %.6f %.6f), CPU (%.6f %.6f %.6f)", index,
          static_cast<double>(actual.x), static_cast<double>(actual.y),
          static_cast<double>(actual.z), static_cast<double>(expected.x),
          static_cast<double>(expected.y), static_cast<double>(expected.z));
      return false;
    }
  }
  for (const size_t start : gray_ramps) {
    const auto black = mapped[start];
    if (black.x != 0.0F || black.y != 0.0F || black.z != 0.0F) {
      SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GT7 black did not map to black");
      return false;
    }
    for (size_t i = start + 1; i < start + gray_samples; ++i) {
      const auto gray = mapped[i];
      if (gray.x < mapped[i - 1].x - gpu_tolerance ||
          !close_to(rgb(gray), {gray.x, gray.x, gray.x}, gpu_tolerance)) {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                     "GT7 gray ramp is not monotonic and neutral");
        return false;
      }
    }
  }
  SDL_Log("GT7 oracle passed: %zu inputs across SDR and 1000/4000/10000-nit "
          "profiles",
          samples.size());
  return true;
}
