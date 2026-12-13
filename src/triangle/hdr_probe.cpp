#include "gt7.hpp"
#include "triangle_renderer.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr gpu::uint32x2 probe_extent{320, 240};
constexpr size_t pixels = size_t{probe_extent.x} * probe_extent.y;
constexpr size_t half_image_bytes = pixels * 4 * sizeof(std::uint16_t);
constexpr size_t encoded_bytes = pixels * 4;
constexpr std::array image_bytes{half_image_bytes, half_image_bytes,
                                 half_image_bytes, encoded_bytes};
constexpr size_t readback_bytes = 3 * half_image_bytes + encoded_bytes;
constexpr auto probe_usage =
    gpu::TextureUsage::color_attachment | gpu::TextureUsage::transfer_source;
enum Tap : std::uint8_t { scene, resolved, display_linear, encoded };
using Readback = std::array<std::span<const gpu::byte>, image_bytes.size()>;

std::uint16_t half_bits(std::span<const gpu::byte> image, size_t component) {
  std::uint16_t bits = 0;
  std::memcpy(&bits, image.data() + component * sizeof(bits), sizeof(bits));
  return bits;
}

float half_channel(std::span<const gpu::byte> image, size_t x, size_t y,
                   size_t channel = 0) {
  const unsigned bits =
      half_bits(image, (y * probe_extent.x + x) * 4 + channel);
  const int exponent = static_cast<int>((bits >> 10U) & 31U);
  const unsigned mantissa = bits & 1023U;
  if (exponent == 31)
    return std::numeric_limits<float>::quiet_NaN();
  const float magnitude =
      exponent == 0
          ? std::ldexp(static_cast<float>(mantissa), -24)
          : std::ldexp(static_cast<float>(1024U + mantissa), exponent - 25);
  return (bits & 0x8000U) != 0 ? -magnitude : magnitude;
}

float half_step(float value) {
  const float magnitude = std::abs(value);
  return magnitude < 0x1p-14F ? 0x1p-24F
                              : std::ldexp(1.0F, std::ilogb(magnitude) - 10);
}

bool check_reference(const Readback &frame) {
  constexpr std::array whites{0.0F, 0.0009765625F, 0.015625F, 0.125F,
                              0.5F, 1.0F,          2.0F,      16.0F};
  for (size_t patch = 0; patch < whites.size(); ++patch) {
    const size_t x = (2 * patch + 1) * probe_extent.x / (2 * whites.size());
    for (size_t channel = 0; channel < 3; ++channel) {
      const float expected = whites[patch];
      if (half_channel(frame[scene], x, 24, channel) != expected ||
          half_channel(frame[resolved], x, 24, channel) != expected) {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "HDR ramp patch %zu failed",
                     patch);
        return false;
      }
    }
  }
  // Twelve units of red survive resolve before the display transform.
  return half_channel(frame[resolved], 20, 72) == 12.0F &&
         half_channel(frame[resolved], 20, 72, 1) == 0.0F;
}

int srgb_code(float linear) {
  const float encoded = linear <= 0.0031308F
                            ? 12.92F * linear
                            : 1.055F * std::pow(linear, 1.0F / 2.4F) - 0.055F;
  return static_cast<int>(std::lround(255.0F * encoded));
}

bool check_mapped_frame(const Readback &frame, float gain,
                        const Gt7Parameters &parameters) {
  int max_code_error = 0;
  for (size_t y = 0; y < probe_extent.y; ++y) {
    for (size_t x = 0; x < probe_extent.x; ++x) {
      const auto scene = frame[resolved];
      const float3 exposed{half_channel(scene, x, y, 0) * gain,
                           half_channel(scene, x, y, 1) * gain,
                           half_channel(scene, x, y, 2) * gain};
      const float3 mapped = gt7::fit_sdr_gamut(gt7::bt2020_to_bt709(
          gt7::map(gt7::bt709_to_bt2020(exposed), parameters)));
      const size_t pixel = (y * probe_extent.x + x) * 4;
      for (size_t channel = 0; channel < 3; ++channel) {
        const float actual_linear =
            half_channel(frame[display_linear], x, y, channel);
        const int actual_code =
            static_cast<int>(frame[encoded][pixel + channel]);
        const int code_error =
            std::abs(actual_code - srgb_code(mapped[channel]));
        // The linear tap itself has FP16 rounding; the encoded tap reads FP32.
        if (!(std::abs(actual_linear - mapped[channel]) <= 0.0008F) ||
            code_error > 1) {
          SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                       "GT7 SDR mismatch at (%zu, %zu), channel %zu: linear "
                       "%.6f vs %.6f, code error %d",
                       x, y, channel, static_cast<double>(actual_linear),
                       static_cast<double>(mapped[channel]), code_error);
          return false;
        }
        max_code_error = std::max(max_code_error, code_error);
      }
    }
  }
  SDL_Log("GT7 display transform passed: max sRGB8 error %d code",
          max_code_error);
  return true;
}

bool check_stripe_filtering(const Readback &frame, Antialiasing aa) {
  // Detect accidental AA bypass on the thin diagonal, not on the flat patches.
  constexpr size_t stripe_begin =
      size_t{probe_extent.x} * (probe_extent.y * 8 / 10);
  for (size_t pixel = stripe_begin; pixel < pixels; ++pixel)
    if (half_bits(frame[scene], pixel * 4) !=
        half_bits(frame[resolved], pixel * 4))
      return aa != Antialiasing::off;
  return aa == Antialiasing::off;
}

bool check_sdr_patches(const Readback &frame) {
  // Full-range RGBA8 after one sRGB transfer, rounded to the closest code.
  constexpr std::array codes{0, 10, 36, 118, 188, 225, 243, 255};
  for (size_t patch = 0; patch < codes.size(); ++patch) {
    const size_t x = (2 * patch + 1) * probe_extent.x / (2 * codes.size());
    const size_t pixel = (size_t{probe_extent.y / 2} * probe_extent.x + x) * 4;
    for (size_t channel = 0; channel < 3; ++channel) {
      const auto actual = static_cast<int>(frame[encoded][pixel + channel]);
      if (std::abs(actual - codes[patch]) > 1) {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                     "SDR patch %zu: expected code %d, got %d", patch,
                     codes[patch], actual);
        return false;
      }
    }
  }
  return true;
}

int pq_code(float linear100) {
  const double normalized =
      std::clamp(static_cast<double>(linear100) / 100.0, 0.0, 1.0);
  const double y = std::pow(normalized, 2610.0 / 16384.0);
  return static_cast<int>(
      std::lround(1023.0 * std::pow((3424.0 / 4096.0 + 2413.0 / 128.0 * y) /
                                        (1.0 + 2392.0 / 128.0 * y),
                                    2523.0 / 32.0)));
}

int unpack_rgb10(std::span<const gpu::byte> image, size_t index,
                 gpu::Format format, size_t channel) {
  std::uint32_t pixel = 0;
  std::memcpy(&pixel, image.data() + index * sizeof(pixel), sizeof(pixel));
  const auto component =
      format == gpu::Format::rgb10a2_unorm ? channel : 2U - channel;
  return static_cast<int>((pixel >> (component * 10U)) & 1023U);
}

bool check_absolute_patches(std::span<const gpu::byte> image,
                            OutputEncoding encoding, gpu::Format format) {
  constexpr std::array pq_codes{0, 22, 497, 520, 594, 712, 769, 497};
  constexpr std::array scrgb_neutrals{0.0F,    0.000125F, 1.0F, 1.25F,
                                      2.5375F, 7.5F,      12.5F};
  // 80 nits of BT.2020 red has two negative components in extended sRGB.
  constexpr float3 scrgb_red{1.660491002F, -0.124550474F, -0.018150763F};
  for (size_t patch = 0; patch < pq_codes.size(); ++patch) {
    const size_t x = (2 * patch + 1) * probe_extent.x / (2 * pq_codes.size());
    for (size_t channel = 0; channel < 3; ++channel) {
      if (encoding == OutputEncoding::scrgb) {
        const float expected = patch < scrgb_neutrals.size()
                                   ? scrgb_neutrals[patch]
                                   : scrgb_red[channel];
        const float actual =
            half_channel(image, x, probe_extent.y / 2, channel);
        if (!(std::abs(actual - expected) <= half_step(expected) + 1.0e-7F)) {
          SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                       "scRGB patch %zu, channel %zu failed", patch, channel);
          return false;
        }
      } else {
        const int expected =
            patch == pq_codes.size() - 1 && channel != 0 ? 0 : pq_codes[patch];
        const int actual =
            unpack_rgb10(image, size_t{probe_extent.y / 2} * probe_extent.x + x,
                         format, channel);
        if (std::abs(actual - expected) > 1) {
          SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                       "HDR10 patch %zu, channel %zu: expected code %d, got %d",
                       patch, channel, expected, actual);
          return false;
        }
      }
    }
  }
  return true;
}

bool check_hdr_scene(std::span<const gpu::byte> image, OutputEncoding encoding,
                     gpu::Format format, const Gt7Parameters &parameters,
                     float gain) {
  struct Sample {
    size_t x, y;
    float3 radiance;
  };
  constexpr std::array samples{Sample{260, 24, {2, 2, 2}},
                               Sample{20, 72, {12, 0, 0}}};
  for (const auto &sample : samples) {
    const auto scene = sample.radiance;
    const auto mapped = gt7::map(
        gt7::bt709_to_bt2020({scene.x * gain, scene.y * gain, scene.z * gain}),
        parameters);
    const auto scrgb = gt7::bt2020_to_bt709(mapped);
    // The primaries conversion can cancel large channels, so the oracle's
    // linear tolerance is relative to the BT.2020 signal before conversion.
    const float signal_error =
        2.5e-4F * std::max({1.0F, mapped.x, mapped.y, mapped.z});
    for (size_t channel = 0; channel < 3; ++channel) {
      if (encoding == OutputEncoding::scrgb) {
        const float expected = 1.25F * scrgb[channel];
        const float actual = half_channel(image, sample.x, sample.y, channel);
        if (!(std::abs(actual - expected) <=
              signal_error + half_step(expected))) {
          SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                       "scRGB scene at (%zu, %zu), channel %zu: %.6f vs %.6f",
                       sample.x, sample.y, channel, static_cast<double>(actual),
                       static_cast<double>(expected));
          return false;
        }
      } else if (std::abs(unpack_rgb10(image,
                                       sample.y * probe_extent.x + sample.x,
                                       format, channel) -
                          pq_code(mapped[channel])) > 1) {
        return false;
      }
    }
  }
  return true;
}

bool save_capture(std::string_view prefix, std::string_view name,
                  const Readback &frame) {
  if (prefix.empty())
    return true;
  constexpr std::array suffixes{"scene.rgba16f", "resolved.rgba16f",
                                "display-linear.rgba16f", "encoded.rgba8"};
  const std::string stem = std::string(prefix) + "-" + std::string(name) + "-";
  for (size_t index = 0; index < frame.size(); ++index) {
    const std::string path = stem + suffixes[index];
    if (!SDL_SaveFile(path.c_str(), frame[index].data(), frame[index].size())) {
      SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not save %s: %s",
                   path.c_str(), SDL_GetError());
      return false;
    }
  }
  return true;
}

} // namespace

bool TriangleRenderer::run_hdr_probe(const char *capture_prefix) {
  if (!verify_gt7())
    return false;

  struct ProbeResources {
    Image encoded_image;
    Image display_image;
    gpu::GpuHeap readback;
    ~ProbeResources() {
      encoded_image.destroy();
      display_image.destroy();
      gpu::destroy_gpu_heap(readback);
    }
  } resources{};

  constexpr gpu::uint32x3 size{probe_extent.x, probe_extent.y, 1};
  if (!resources.encoded_image.create(
          device_,
          {.extent = size, .format = capture_format, .usage = probe_usage}) ||
      !resources.display_image.create(
          device_,
          {.extent = size, .format = scene_format, .usage = probe_usage})) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not allocate probe images");
    return false;
  }
  resources.readback =
      gpu::create_gpu_heap(device_, readback_bytes, gpu::MemoryType::readback);
  if (!resources.readback.range.cpu) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not allocate probe readback");
    return false;
  }

  // The host waits after every sample, so the first frame slot is enough.
  const auto &slot = frames_.front();
  auto *setup = gpu::begin_commands(slot.commands);
  gpu::initialize_texture(setup, resources.encoded_image.texture);
  gpu::initialize_texture(setup, resources.display_image.texture);
  if (!resize_targets(setup, probe_extent)) {
    gpu::end_commands(setup);
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not allocate scene targets");
    return false;
  }
  finish_upload(setup);

  const auto capture = [&](const FrameSample &sample) {
    auto *commands = gpu::begin_commands(slot.commands);
    record_frame(commands, slot, sample,
                 {resources.encoded_image.view, capture_format},
                 resources.display_image.view);
    gpu::barrier(commands, gpu::Stage::color_output, gpu::Access::color_write,
                 gpu::Stage::transfer, gpu::Access::transfer_read);
    const std::array sources{
        color_.texture, resolved_.texture ? resolved_.texture : color_.texture,
        resources.display_image.texture, resources.encoded_image.texture};
    Readback frame{};
    size_t offset = 0;
    for (size_t index = 0; index < sources.size(); ++index) {
      const size_t bytes = image_bytes[index];
      gpu::copy_texture_to_memory(
          commands, sources[index],
          {.gpu = resources.readback.range.gpu + offset, .size = bytes});
      frame[index] = {resources.readback.range.cpu + offset, bytes};
      offset += bytes;
    }

    // The pinned readback heap is host coherent; visibility still needs a
    // transfer-to-host dependency and a completed submission.
    gpu::barrier(commands, gpu::Stage::transfer, gpu::Access::transfer_write,
                 gpu::Stage::host, gpu::Access::host_read);
    gpu::end_commands(commands);
    ++completion_.value;
    gpu::submit(device_, {.commands = {commands}, .completion = completion_});
    gpu::wait_timeline(completion_);
    gpu::reset_command_pool(slot.commands);
    advance_history(sample.offset_uv);
    return frame; // Valid until the next sample overwrites the mapped heap.
  };

  const std::string_view prefix = capture_prefix ? capture_prefix : "";
  const auto reference = capture({.jitter = false});
  size_t invalid = 0;
  for (size_t pixel = 0; pixel < pixels; ++pixel)
    if (half_bits(reference[scene], pixel * 4 + 3) == 0x4000)
      ++invalid;
  if (invalid != 0 || !check_reference(reference)) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                 "HDR reference failed (%zu out-of-range scene pixels)",
                 invalid);
    return false;
  }
  if (!check_mapped_frame(reference, exposure_gain_, gt7_sdr_))
    return false;
  // The baseline AA gate uses 0 EV. At other exposures a bounded proxy can
  // legitimately place this edge below the contrast threshold.
  if (exposure_ev_ == 0.0F &&
      !check_stripe_filtering(reference, antialiasing_)) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                 "Unexpected AA on the HDR stripe (%s)",
                 aa_name(antialiasing_));
    return false;
  }
  if (!save_capture(prefix, "reference", reference))
    return false;
  const std::span first_capture(resources.readback.range.cpu, readback_bytes);
  const std::vector replay_reference(first_capture.begin(),
                                     first_capture.end());
  reset_history();
  capture({.jitter = false});
  if (!std::ranges::equal(replay_reference, first_capture)) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "HDR reference replay differed");
    return false;
  }

  reset_history();
  capture({});
  const auto motion = capture({.offset_uv = 0.2F});
  // Interior of the HDR stripe and the place it just vacated.
  const float vacated = half_channel(motion[resolved], 117, 210);
  if (!(half_channel(motion[resolved], 181, 210) >= 7.9F &&
        half_channel(motion[scene], 117, 210) < 0.025F &&
        std::isfinite(vacated))) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "HDR moving stripe resolve failed");
    return false;
  }
  if (!save_capture(prefix, "motion", motion))
    return false;

  reset_history();
  const auto cut = capture({.offset_uv = -0.2F});
  if (!(half_channel(cut[resolved], 53, 210) >= 7.9F &&
        half_channel(cut[resolved], 181, 210) < 0.025F)) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                 "HDR history reset retained old color");
    return false;
  }
  if (!save_capture(prefix, "cut", cut))
    return false;

  reset_history();
  const auto patches =
      capture({.jitter = false, .patch = {.pattern = PatchPattern::sdr_codes}});
  if (!check_sdr_patches(patches) || !save_capture(prefix, "patches", patches))
    return false;
  if (!verify_hdr_outputs(capture_prefix))
    return false;

  const char *driver_files = SDL_getenv("VK_DRIVER_FILES");
  if (!driver_files)
    driver_files = SDL_getenv("VK_ICD_FILENAMES");
  if (!driver_files)
    driver_files = "(default loader selection)";
  const auto [width, height] = probe_extent;
  SDL_Log("SDR fixture passed: %ux%u, %s, %s, driver %s, BT.709/D65, %.2f EV, "
          "GT7 SDR; vacated stripe sample %.4f",
          width, height, aa_name(antialiasing_), device_name(), driver_files,
          static_cast<double>(exposure_ev_), static_cast<double>(vacated));
  if (!prefix.empty()) {
    const std::string path = std::string(prefix) + "-capture.txt";
    char *metadata = nullptr;
    const int length = SDL_asprintf(
        &metadata,
        "%ux%u, tightly packed top-down RGBA\n"
        "GPU: %s\nVulkan ICD selection: %s\n"
        "AA: %s\nBT.709/D65, fixed %.2f EV\n"
        "Display: GT7 SDR (250-nit reference curve, relative sRGB output)\n"
        "Scene, resolve and display-linear: little-endian RGBA binary16\n"
        "Encoded: RGBA8 with sRGB RGB and linear alpha\n"
        "Absolute HDR patches: signed scRGB RGBA16F and full-range BT.2020 PQ "
        "RGB10A2\n"
        "Reference/patches: no jitter; motion/cut: normal AA phases\n"
        "Scene diagnostic alpha 2 marks invalid input; history alpha is not "
        "opacity\n",
        width, height, device_name(), driver_files, aa_name(antialiasing_),
        static_cast<double>(exposure_ev_));
    const bool saved =
        length >= 0 && SDL_SaveFile(path.c_str(), metadata, size_t(length));
    SDL_free(metadata);
    if (!saved) {
      SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not save %s: %s",
                   path.c_str(), SDL_GetError());
      return false;
    }
  }
  return true;
}

bool TriangleRenderer::verify_hdr_outputs(const char *capture_prefix) {
  struct ProbeTarget {
    gpu::Format format;
    OutputEncoding encoding;
    const char *suffix;
    size_t bytes;
  };
  constexpr std::array targets{
      ProbeTarget{gpu::Format::rgba16_float, OutputEncoding::scrgb,
                  "scrgb.rgba16f", half_image_bytes},
      ProbeTarget{gpu::Format::rgb10a2_unorm, OutputEncoding::hdr10,
                  "hdr10.a2b10g10r10", encoded_bytes},
      ProbeTarget{gpu::Format::bgr10a2_unorm, OutputEncoding::hdr10,
                  "hdr10.a2r10g10b10", encoded_bytes},
  };
  bool verified_pq = false;
  gt7_hdr_ = gt7::hdr_parameters(1000);
  const auto &slot = frames_.front();
  for (const auto &target : targets) {
    if (!gpu::supports_texture_format(device_, target.format, probe_usage)) {
      SDL_Log("Offscreen %s attachment is not supported", target.suffix);
      if (target.encoding == OutputEncoding::scrgb)
        return false;
      continue;
    }
    struct Resources {
      Image output;
      gpu::GpuHeap readback;
      ~Resources() {
        output.destroy();
        gpu::destroy_gpu_heap(readback);
      }
    } resources{};
    if (!prepare_output_pipeline(target.format) ||
        !resources.output.create(device_,
                                 {.extent = {probe_extent.x, probe_extent.y, 1},
                                  .format = target.format,
                                  .usage = probe_usage})) {
      SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not create %s probe",
                   target.suffix);
      return false;
    }
    resources.readback =
        gpu::create_gpu_heap(device_, target.bytes, gpu::MemoryType::readback);
    if (!resources.readback.range.cpu)
      return false;

    const auto capture = [&](PatchPattern pattern) {
      reset_history();
      auto *commands = gpu::begin_commands(slot.commands);
      if (pattern == PatchPattern::none)
        gpu::initialize_texture(commands, resources.output.texture);
      record_frame(commands, slot,
                   {.jitter = false, .patch = {.pattern = pattern}},
                   {resources.output.view, target.format, target.encoding});
      gpu::barrier(commands, gpu::Stage::color_output, gpu::Access::color_write,
                   gpu::Stage::transfer, gpu::Access::transfer_read);
      gpu::copy_texture_to_memory(commands, resources.output.texture,
                                  gpu::gpu_range(resources.readback));
      gpu::barrier(commands, gpu::Stage::transfer, gpu::Access::transfer_write,
                   gpu::Stage::host, gpu::Access::host_read);
      gpu::end_commands(commands);
      ++completion_.value;
      gpu::submit(device_, {.commands = {commands}, .completion = completion_});
      gpu::wait_timeline(completion_);
      gpu::reset_command_pool(slot.commands);
      return std::span<const gpu::byte>(resources.readback.range.cpu,
                                        target.bytes);
    };

    if (!check_hdr_scene(capture(PatchPattern::none), target.encoding,
                         target.format, gt7_hdr_, exposure_gain_)) {
      SDL_LogError(SDL_LOG_CATEGORY_RENDER, "%s GT7 scene readback failed",
                   target.suffix);
      return false;
    }
    const auto patches = capture(PatchPattern::hdr_ramp);
    if (!check_absolute_patches(patches, target.encoding, target.format))
      return false;
    if (capture_prefix && *capture_prefix) {
      const auto path =
          std::string(capture_prefix) + "-absolute-patches-" + target.suffix;
      if (!SDL_SaveFile(path.c_str(), patches.data(), patches.size())) {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not save %s: %s",
                     path.c_str(), SDL_GetError());
        return false;
      }
    }
    SDL_Log("Offscreen %s: GT7 scene and absolute output patches passed",
            target.suffix);
    verified_pq |= target.encoding == OutputEncoding::hdr10;
  }
  if (!verified_pq)
    SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                 "No HDR10 10-bit attachment could be validated");
  return verified_pq;
}
