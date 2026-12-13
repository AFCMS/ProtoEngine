#include "triangle_renderer.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <chrono>
#include <stdlib.h>
#include <string>

namespace {

constexpr gpu::Format swapchain_format = gpu::Format::bgra8_srgb;
constexpr float orbit_radians_per_pixel = 0.01F;

struct Options {
  Antialiasing aa = Antialiasing::off;
  bool vsync = true;
  bool animate = false;
  const char *model = nullptr;
};

void log_graphics_error(const char *message, bool fatal) noexcept {
  SDL_LogError(SDL_LOG_CATEGORY_RENDER, "NoGraphicsAPI%s: %s",
               fatal ? " (fatal)" : "", message);
}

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

  gpu::set_error_callback(log_graphics_error);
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
  TriangleRenderer renderer(options.aa);
  if (!renderer.initialize(description, model_path))
    return EXIT_FAILURE;

  SDL_Log("Rendering with %s (%s, vsync %s, %s)", renderer.device_name(),
          SDL_GetCurrentVideoDriver(), options.vsync ? "on" : "off",
          aa_name(options.aa));

  const Uint64 start = SDL_GetTicks();
  auto previous_frame = std::chrono::steady_clock::now();
  for (;;) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_EVENT_QUIT ||
          event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
        return EXIT_SUCCESS;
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
        renderer.orbit_camera(-event.motion.xrel * orbit_radians_per_pixel,
                              event.motion.yrel * orbit_radians_per_pixel);
      }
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

    float offset_uv = 0.0F;
    if (options.animate) {
      constexpr Uint64 period_ms = 2400;
      const auto elapsed = (SDL_GetTicks() - start) % period_ms;
      offset_uv = 0.16F * SDL_sinf(2.0F * SDL_PI_F *
                                   static_cast<float>(elapsed) / period_ms);
    }

    const auto frame_time = std::chrono::steady_clock::now();
    const std::chrono::duration<float> frame_interval = frame_time - previous_frame;
    switch (renderer.draw_frame(offset_uv, frame_interval.count())) {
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
    else {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "Usage: protoengine_triangle [--no-vsync] [--animate] "
                   "[--aa=off|1x|t2x] [--model[=path.gltf|path.glb]]");
      return EXIT_FAILURE;
    }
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
