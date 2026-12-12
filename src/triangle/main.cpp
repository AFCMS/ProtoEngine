#include <NoGraphicsAPI/NoGraphicsAPI.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdlib.h>

namespace {

constexpr gpu::Format swapchain_format = gpu::Format::bgra8_srgb;
constexpr gpu::uint32 frames_in_flight = 2;

struct TriangleGpu {
  gpu::Device *device = nullptr;
  gpu::PSO *pipeline = nullptr;
  gpu::TimelinePoint completion{};
  gpu::CommandPool *pools[frames_in_flight]{};

  TriangleGpu() = default;
  TriangleGpu(const TriangleGpu &) = delete;
  TriangleGpu &operator=(const TriangleGpu &) = delete;

  ~TriangleGpu() {
    if (!device)
      return;

    gpu::wait_idle(device);
    for (gpu::CommandPool *pool : pools)
      gpu::destroy_command_pool(pool);
    gpu::destroy_timeline_semaphore(completion.semaphore);
    gpu::destroy_pso(pipeline);
    gpu::destroy_device(device);
  }
};

void log_graphics_error(const char *message, bool fatal) noexcept {
  SDL_LogError(SDL_LOG_CATEGORY_RENDER, "NoGraphicsAPI%s: %s",
               fatal ? " (fatal)" : "", message);
}

gpu::Span<gpu::byte> load_shader(const char *base_path, const char *filename) {
  char *path = nullptr;
  if (SDL_asprintf(&path, "%sshaders/%s", base_path, filename) < 0) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not form shader path for %s",
                 filename);
    return {};
  }

  size_t size = 0;
  void *data = SDL_LoadFile(path, &size);
  if (!data)
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not load %s: %s", path,
                 SDL_GetError());
  SDL_free(path);
  return {static_cast<gpu::byte *>(data), size};
}

gpu::PSO *create_triangle_pipeline(gpu::Device *device) {
  const char *base_path = SDL_GetBasePath();
  if (!base_path) {
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not find shader directory: %s",
                 SDL_GetError());
    return nullptr;
  }

  const gpu::Span<gpu::byte> vertex =
      load_shader(base_path, "triangle.vert.shader");
  if (!vertex.data)
    return nullptr;

  const gpu::Span<gpu::byte> fragment =
      load_shader(base_path, "triangle.frag.shader");
  gpu::PSO *pipeline = nullptr;
  if (fragment.data) {
    pipeline = gpu::create_graphics_pso(
        device, {.vertex = {.code = {vertex.data, vertex.size},
                            .entry_point = "vertexMain"},
                 .fragment = {.code = {fragment.data, fragment.size},
                              .entry_point = "fragmentMain"},
                 .color_targets = {{.format = swapchain_format}}});
  }
  SDL_free(fragment.data);
  SDL_free(vertex.data);
  return pipeline;
}

int show_triangle(SDL_Window *window, bool vsync) {
  const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
  gpu::DeviceDesc description{.swapchain_format = swapchain_format,
                              .vsync = vsync,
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
  TriangleGpu graphics;
  graphics.device = gpu::create_device(description).device;
  if (!graphics.device)
    return EXIT_FAILURE;

  graphics.pipeline = create_triangle_pipeline(graphics.device);
  if (!graphics.pipeline)
    return EXIT_FAILURE;

  graphics.completion.semaphore =
      gpu::create_timeline_semaphore(graphics.device);
  if (!graphics.completion.semaphore)
    return EXIT_FAILURE;

  for (gpu::CommandPool *&pool : graphics.pools) {
    pool = gpu::create_command_pool(graphics.device);
    if (!pool)
      return EXIT_FAILURE;
  }

  SDL_Log("Rendering with %s (%s, vsync %s)",
          gpu::get_device_caps(graphics.device).device_name,
          SDL_GetCurrentVideoDriver(), vsync ? "on" : "off");

  for (;;) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_EVENT_QUIT ||
          event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
        return EXIT_SUCCESS;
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
      SDL_WaitEventTimeout(nullptr, 100);
      continue;
    }

    // Reuse a command pool only after the submission that last used it
    // finishes.
    if (graphics.completion.value >= frames_in_flight) {
      gpu::wait_timeline(
          {.semaphore = graphics.completion.semaphore,
           .value = graphics.completion.value - frames_in_flight + 1});
    }
    gpu::CommandPool *pool =
        graphics.pools[graphics.completion.value % frames_in_flight];
    gpu::reset_command_pool(pool);
    gpu::CommandBuffer *commands = gpu::begin_commands(pool);
    const gpu::SwapchainFrame frame = gpu::acquire(commands);
    if (!frame.render_view) {
      gpu::end_commands(commands);
      SDL_WaitEventTimeout(nullptr, 16);
      continue;
    }

    gpu::begin_render_pass(
        commands,
        {.colors = {{.render_view = frame.render_view,
                     .load = gpu::LoadOp::clear,
                     .clear = {.x = 0.012F, .y = 0.016F, .z = 0.026F}}}});
    gpu::bind_pso(commands, graphics.pipeline);
    gpu::draw(commands, nullptr, 3);
    gpu::end_render_pass(commands);
    gpu::end_commands(commands);
    ++graphics.completion.value;
    gpu::submit_and_present(
        graphics.device,
        {.commands = {commands}, .completion = graphics.completion});
  }
}

} // namespace

int main(int argc, char **argv) {
  const bool no_vsync = argc == 2 && SDL_strcmp(argv[1], "--no-vsync") == 0;
  if (argc > 1 && !no_vsync) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Usage: protoengine_triangle [--no-vsync]");
    return EXIT_FAILURE;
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
    status = show_triangle(window, !no_vsync);
    SDL_DestroyWindow(window);
  } else {
    SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "Could not create the SDL3 window: %s",
                 SDL_GetError());
  }
  SDL_Quit();
  return status;
}
