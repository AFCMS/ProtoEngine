#include "triangle_renderer.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <optional>
#include <stdlib.h>
#include <string>

const char *aa_name(Antialiasing mode) {
  switch (mode) {
  case Antialiasing::off:
    return "no AA";
  case Antialiasing::smaa1x:
    return "SMAA 1x";
  case Antialiasing::smaa_t2x:
    return "SMAA T2x";
  }
  return "";
}

namespace {

constexpr gpu::Format swapchain_format = gpu::Format::bgra8_srgb;
constexpr float orbit_radians_per_pixel = 0.01F;

struct Options {
  Antialiasing aa = Antialiasing::off;
  Fixture fixture = Fixture::none;
  OutputEncoding output = OutputEncoding::sdr;
  bool vsync = true;
  bool animate = false;
  float exposure_ev = 0.0F;
  std::optional<float> peak_nits;
  std::optional<float> full_frame_nits;
  std::optional<float> black_nits;
  std::optional<float> ui_white_nits;
  std::optional<float> patch_nits;
  const char *model = nullptr;
  const char *capture_prefix = nullptr;
};

bool parse_number(const char *text, float &number, float minimum,
                  float maximum) {
  const auto *end = text + SDL_strlen(text);
  if (*text == '+') {
    ++text;
    if (*text == '-')
      return false;
  }
  const auto result = std::from_chars(text, end, number);
  return result.ec == std::errc{} && result.ptr == end &&
         std::isfinite(number) && number >= minimum && number <= maximum;
}

bool parse_luminance(const char *text, std::optional<float> &value,
                     float minimum = 0.0F) {
  float parsed = 0.0F;
  if (!parse_number(text, parsed, minimum, 10000.0F)) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Luminance needs a finite value between %.0f and 10000 nits",
                 static_cast<double>(minimum));
    return false;
  }
  value = parsed;
  return true;
}

bool parse_output(const char *value, OutputEncoding &output) {
  if (SDL_strcmp(value, "sdr") == 0)
    output = OutputEncoding::sdr;
  else if (SDL_strcmp(value, "scrgb") == 0)
    output = OutputEncoding::scrgb;
  else if (SDL_strcmp(value, "hdr10") == 0)
    output = OutputEncoding::hdr10;
  else {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "--output needs sdr, scrgb or hdr10");
    return false;
  }
  return true;
}

struct DisplayCalibration {
  OutputEncoding output;
  float peak_nits = 0.0F;
  float ui_white_nits = 203.0F;
};

DisplayCalibration display_calibration(SDL_Window *window,
                                       SDL_DisplayID initial,
                                       const Options &options,
                                       bool hdr_state_known) {
  const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
  const auto properties = SDL_GetWindowProperties(window);
  const bool hdr_reported = SDL_GetBooleanProperty(
      properties, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);
  DisplayCalibration result{.output = options.output};
  const char *peak_source = "not supplied";
  float system_white = 203.0F;
#if defined(_WIN32)
  // SDL derives these Windows values from DXGI peak and the OS SDR white
  // setting. In scRGB, the white multiplier is relative to 80 nits.
  hdr_state_known = true;
  if (hdr_reported) {
    system_white =
        80.0F * SDL_GetFloatProperty(
                    properties, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 1.0F);
    result.peak_nits =
        system_white * SDL_GetFloatProperty(properties,
                                            SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT,
                                            1.0F);
    peak_source = "Windows report";
  }
#endif
  const bool on_calibrated_display = display != 0 && display == initial;
  if (on_calibrated_display && options.peak_nits) {
    result.peak_nits = *options.peak_nits;
    peak_source = "manual";
  }
  if (!std::isfinite(result.peak_nits) || result.peak_nits > 10000.0F)
    result.peak_nits = 0.0F;
  result.ui_white_nits = options.ui_white_nits.value_or(system_white);
  if (result.peak_nits >= 250.0F)
    result.ui_white_nits =
        std::min(result.ui_white_nits, 0.9F * result.peak_nits);

  const char *display_name = SDL_GetDisplayName(display);
  SDL_Log("Display %s (id %u, %s): peak %.1f nits (%s), UI white %.1f nits",
          display_name ? display_name : "(unknown)", display,
          hdr_reported      ? "SDL reports HDR"
          : hdr_state_known ? "HDR disabled"
                            : "HDR state unconfirmed",
          static_cast<double>(result.peak_nits), peak_source,
          static_cast<double>(result.ui_white_nits));
  if (on_calibrated_display && options.full_frame_nits)
    SDL_Log("Manual full-field capability: %.1f nits",
            static_cast<double>(*options.full_frame_nits));
  if (on_calibrated_display && options.black_nits)
    SDL_Log("Manual black level: %.4f nits",
            static_cast<double>(*options.black_nits));
  if (hdr_state_known && !hdr_reported) {
    result.output = OutputEncoding::sdr;
    SDL_Log("Desktop HDR is disabled; using SDR");
  }
  return result;
}

void log_graphics_error(const char *message, bool fatal) noexcept {
  SDL_LogError(SDL_LOG_CATEGORY_RENDER, "NoGraphicsAPI%s: %s",
               fatal ? " (fatal)" : "", message);
}

int show_triangle(SDL_Window *window, const Options &options) {
  const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
  gpu::DeviceDesc description{.swapchain_format = swapchain_format,
                              .vsync = options.vsync,
                              .timestamp_query_count = 0};

#if defined(__linux__)
  // petafab keeps this borrowed handle and reads the drawable extent on
  // acquire.
  gpu::LinuxWindow native_window{};
  native_window.wayland_surface = SDL_GetPointerProperty(
      properties, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
  if (native_window.wayland_surface) {
    native_window.display = SDL_GetPointerProperty(
        properties, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
  } else {
    native_window.display = SDL_GetPointerProperty(
        properties, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    native_window.x11_window = static_cast<unsigned long>(SDL_GetNumberProperty(
        properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
  }
  if (native_window.display &&
      (native_window.wayland_surface || native_window.x11_window))
    description.window = &native_window;

  int width = 0;
  int height = 0;
  if (!SDL_GetWindowSizeInPixels(window, &width, &height)) {
    SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "Could not read drawable size: %s",
                 SDL_GetError());
    return EXIT_FAILURE;
  }
  native_window.extent = {.x = static_cast<gpu::uint32>(width),
                          .y = static_cast<gpu::uint32>(height)};
#else
  description.window = SDL_GetPointerProperty(
      properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#endif

  if (!description.window) {
    SDL_LogError(SDL_LOG_CATEGORY_VIDEO,
                 "SDL's %s video driver did not provide a usable native window",
                 SDL_GetCurrentVideoDriver());
    return EXIT_FAILURE;
  }

  std::string bundled_model;
  const char *model_path = options.model;
  if (model_path && *model_path == '\0') {
    const char *base_path = SDL_GetBasePath();
    if (!base_path) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "Could not locate bundled model: %s", SDL_GetError());
      return EXIT_FAILURE;
    }
    bundled_model = std::string(base_path) + "models/cube.gltf";
    model_path = bundled_model.c_str();
  }
  TriangleRenderer renderer(options.aa, options.fixture, options.exposure_ev);
  if (!renderer.initialize(description, model_path))
    return EXIT_FAILURE;

  SDL_Log("Rendering with %s (%s, vsync %s, %s, GT7 at %.2f EV)",
          renderer.device_name(), SDL_GetCurrentVideoDriver(),
          options.vsync ? "on" : "off", aa_name(options.aa),
          static_cast<double>(options.exposure_ev));

  const Uint64 start = SDL_GetTicks();
  auto previous_frame = std::chrono::steady_clock::now();
  const auto initial_display = SDL_GetDisplayForWindow(window);
  DisplayCalibration display{.output = options.output};
  bool refresh_output = options.output != OutputEncoding::sdr;
  bool hdr_state_known = false;
  DisplayPatch patch{.pattern = PatchPattern::hdr_single,
                     .nits = options.patch_nits.value_or(203.0F),
                     .coverage = 0.1F};
  bool patch_status_changed = options.fixture == Fixture::hdr_patches;
  for (;;) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_EVENT_QUIT ||
          event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
        return EXIT_SUCCESS;
      if (options.output != OutputEncoding::sdr) {
        switch (event.type) {
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
          hdr_state_known = false;
          refresh_output = true;
          break;
        case SDL_EVENT_WINDOW_HDR_STATE_CHANGED:
          hdr_state_known = true;
          refresh_output = true;
          break;
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
          refresh_output = true;
          break;
        default:
          break;
        }
      }
      if (options.fixture == Fixture::hdr_patches &&
          event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
        constexpr std::array nits{0.0F,   0.01F,  80.0F,  100.0F,
                                  203.0F, 600.0F, 1000.0F};
        const auto key = event.key.key;
        if (key >= SDLK_1 && key <= SDLK_7) {
          patch.nits = nits[key - SDLK_1];
          patch_status_changed = true;
        } else if (key == SDLK_8) {
          patch.nits = display.ui_white_nits;
          patch_status_changed = true;
        } else if (key == SDLK_9 && display.peak_nits > 0.0F) {
          patch.nits = display.peak_nits;
          patch_status_changed = true;
        } else if (key == SDLK_SPACE) {
          patch.coverage = patch.coverage == 1.0F ? 0.1F : 1.0F;
          patch_status_changed = true;
        }
      }
      if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F &&
          !event.key.repeat) {
        const bool fullscreen =
            (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
        if (!SDL_SetWindowFullscreen(window, !fullscreen))
          SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "Could not toggle fullscreen: %s",
                      SDL_GetError());
      }
      if (event.type == SDL_EVENT_MOUSE_MOTION &&
          (event.motion.state & SDL_BUTTON_LMASK) != 0) {
        renderer.orbit_camera(
            {.yaw = -event.motion.xrel * orbit_radians_per_pixel,
             .pitch = event.motion.yrel * orbit_radians_per_pixel});
      }
      if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED &&
          options.fixture == Fixture::hdr_patches)
        patch_status_changed = true;
#if defined(__linux__)
      if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        native_window.extent = {
            .x = static_cast<gpu::uint32>(event.window.data1),
            .y = static_cast<gpu::uint32>(event.window.data2)};
      }
#endif
    }

    if (SDL_GetWindowFlags(window) &
        (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) {
      renderer.reset_history();
      SDL_WaitEventTimeout(nullptr, 100);
      continue;
    }

    if (refresh_output) {
      display = display_calibration(window, initial_display, options,
                                    hdr_state_known);
      const auto error =
          renderer.configure_output(display.output, display.peak_nits);
      if (error == gpu::Error::out_of_date) {
        SDL_WaitEventTimeout(nullptr, 16);
        continue;
      }
      if (error != gpu::Error::none) {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER,
                     "Output configuration failed (error %d)",
                     static_cast<int>(error));
        return EXIT_FAILURE;
      }
      refresh_output = false;
      patch_status_changed = options.fixture == Fixture::hdr_patches;
    }

    float offset_uv = 0.0F;
    if (options.animate) {
      constexpr Uint64 period_ms = 2400;
      const auto elapsed = (SDL_GetTicks() - start) % period_ms;
      offset_uv = 0.16F * SDL_sinf(2.0F * SDL_PI_F *
                                   static_cast<float>(elapsed) / period_ms);
    }

    const auto frame_time = std::chrono::steady_clock::now();
    const auto prior_encoding = renderer.output_encoding();
    const DisplayPatch frame_patch =
        options.fixture == Fixture::hdr_patches ? patch : DisplayPatch{};
    const auto status = renderer.draw_frame(
        offset_uv, frame_time - previous_frame, frame_patch);
    if (status == FrameStatus::submitted &&
        options.fixture == Fixture::hdr_patches &&
        (patch_status_changed ||
         renderer.output_encoding() != prior_encoding)) {
      const auto encoding = renderer.output_encoding();
      char title[160];
      if (encoding == OutputEncoding::sdr)
        SDL_snprintf(title, sizeof(title),
                     "ProtoEngine | SDR fallback (not an HDR calibration)");
      else
        SDL_snprintf(title, sizeof(title),
                     "ProtoEngine | %s | %.2f nits | %.0f%% area",
                     output_name(encoding), static_cast<double>(patch.nits),
                     100.0 * static_cast<double>(patch.coverage));
      SDL_SetWindowTitle(window, title);
      int drawable_width = 0;
      int drawable_height = 0;
      if (SDL_GetWindowSizeInPixels(window, &drawable_width, &drawable_height))
        SDL_Log("%s (%dx%d pixels)", title, drawable_width, drawable_height);
      else
        SDL_Log("%s", title);
      patch_status_changed = false;
    }
    switch (status) {
    case FrameStatus::submitted:
      previous_frame = frame_time;
      break;
    case FrameStatus::unavailable:
      SDL_WaitEventTimeout(nullptr, 16);
      break;
    case FrameStatus::error:
      return EXIT_FAILURE;
    }
  }
}

} // namespace

int main(int argc, char **argv) {
  Options options;
  for (int index = 1; index < argc; ++index) {
    const char *arg = argv[index];
    if (SDL_strcmp(arg, "--no-vsync") == 0)
      options.vsync = false;
    else if (SDL_strcmp(arg, "--animate") == 0)
      options.animate = true;
    else if (SDL_strcmp(arg, "--model") == 0)
      options.model = "";
    else if (SDL_strncmp(arg, "--model=", 8) == 0 && arg[8] != '\0')
      options.model = arg + 8;
    else if (SDL_strcmp(arg, "--aa=off") == 0)
      options.aa = Antialiasing::off;
    else if (SDL_strcmp(arg, "--aa=1x") == 0)
      options.aa = Antialiasing::smaa1x;
    else if (SDL_strcmp(arg, "--aa=t2x") == 0)
      options.aa = Antialiasing::smaa_t2x;
    else if (SDL_strncmp(arg, "--exposure=", 11) == 0) {
      if (!parse_number(arg + 11, options.exposure_ev, -16.0F, 16.0F)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "--exposure needs a finite EV between -16 and +16");
        return EXIT_FAILURE;
      }
    } else if (SDL_strncmp(arg, "--output=", 9) == 0) {
      if (!parse_output(arg + 9, options.output))
        return EXIT_FAILURE;
    } else if (SDL_strncmp(arg, "--peak-nits=", 12) == 0) {
      if (!parse_luminance(arg + 12, options.peak_nits, 1.0F))
        return EXIT_FAILURE;
    } else if (SDL_strncmp(arg, "--full-frame-nits=", 18) == 0) {
      if (!parse_luminance(arg + 18, options.full_frame_nits, 1.0F))
        return EXIT_FAILURE;
    } else if (SDL_strncmp(arg, "--black-nits=", 13) == 0) {
      if (!parse_luminance(arg + 13, options.black_nits))
        return EXIT_FAILURE;
    } else if (SDL_strncmp(arg, "--ui-white-nits=", 16) == 0) {
      if (!parse_luminance(arg + 16, options.ui_white_nits, 1.0F))
        return EXIT_FAILURE;
    } else if (SDL_strncmp(arg, "--patch-nits=", 13) == 0) {
      if (!parse_luminance(arg + 13, options.patch_nits))
        return EXIT_FAILURE;
    } else if (SDL_strcmp(arg, "--fixture=hdr") == 0)
      options.fixture = Fixture::hdr_scene;
    else if (SDL_strcmp(arg, "--fixture=sdr-patches") == 0)
      options.fixture = Fixture::sdr_patches;
    else if (SDL_strcmp(arg, "--fixture=hdr-patches") == 0)
      options.fixture = Fixture::hdr_patches;
    else if (SDL_strcmp(arg, "--hdr-probe") == 0)
      options.capture_prefix = "";
    else if (SDL_strncmp(arg, "--hdr-probe=", 12) == 0 && arg[12] != '\0')
      options.capture_prefix = arg + 12;
    else {
      SDL_LogError(
          SDL_LOG_CATEGORY_APPLICATION,
          "Usage: protoengine_triangle [--no-vsync] [--animate] "
          "[--output=sdr|scrgb|hdr10] [--peak-nits=N] [--full-frame-nits=N] "
          "[--black-nits=N] [--ui-white-nits=N] [--patch-nits=N] "
          "[--aa=off|1x|t2x] [--exposure=EV] [--model[=path.gltf|path.glb] | "
          "--fixture=hdr|sdr-patches|hdr-patches | "
          "--hdr-probe[=capture-prefix]]");
      return EXIT_FAILURE;
    }
  }

  if ((options.fixture == Fixture::hdr_patches &&
       options.output == OutputEncoding::sdr) ||
      ((options.fixture == Fixture::sdr_patches || options.capture_prefix) &&
       options.output != OutputEncoding::sdr) ||
      (options.patch_nits && options.fixture != Fixture::hdr_patches)) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "HDR patches need --output=scrgb or hdr10; SDR patches and "
                 "the headless probe do not select a window HDR mode");
    return EXIT_FAILURE;
  }
  if (options.peak_nits &&
      ((options.full_frame_nits &&
        *options.full_frame_nits > *options.peak_nits) ||
       (options.black_nits && *options.black_nits >= *options.peak_nits))) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Full-field luminance cannot exceed peak, and black must be "
                 "below peak");
    return EXIT_FAILURE;
  }

  if ((options.model && options.fixture != Fixture::none) ||
      (options.capture_prefix && (options.model || options.animate ||
                                  options.fixture != Fixture::none))) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Choose a model, a windowed fixture, or the fixed HDR probe");
    return EXIT_FAILURE;
  }

  gpu::set_error_callback(log_graphics_error);
  if (options.capture_prefix) {
    TriangleRenderer renderer(options.aa, Fixture::hdr_scene,
                              options.exposure_ev);
    return renderer.initialize({.timestamp_query_count = 0}, nullptr) &&
                   renderer.run_hdr_probe(options.capture_prefix)
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
  }

  if (!SDL_Init(SDL_INIT_VIDEO)) {
    SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "Could not initialize SDL3: %s",
                 SDL_GetError());
    return EXIT_FAILURE;
  }

  SDL_Window *window = SDL_CreateWindow(
      "ProtoEngine", 960, 640,
      SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  int status = EXIT_FAILURE;
  if (window) {
    status = show_triangle(window, options);
    SDL_DestroyWindow(window);
  } else {
    SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "Could not create the SDL3 window: %s",
                 SDL_GetError());
  }
  SDL_Quit();
  return status;
}
