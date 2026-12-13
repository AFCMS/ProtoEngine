# ProtoEngine

ProtoEngine's first deliverable is a native glTF renderer, without an editor UI
or C# scripting. The C++23 library and its module smoke test build without
graphics dependencies. The optional triangle opens the first native window.

## Linux (x64 and ARM64)

The [CI matrix](.github/workflows/ci.yml) covers the supported Linux releases on
both architectures:

| Distribution     | CI toolchain                                                     |
| ---------------- | ---------------------------------------------------------------- |
| Ubuntu 26.04 LTS | Clang 23 from [LLVM's package repository](https://apt.llvm.org/) |
| Fedora 45        | Fedora's Clang 23                                                |

Install CMake 3.28+, Ninja 1.11+, and the compiler with its matching
`clang-scan-deps`. Ubuntu's LLVM 23 packages are `clang-23`, `clang-tools-23`,
`clang-tidy-23`, and `clang-format-23`. On Fedora, use `clang` and
`clang-tools-extra`. The same preset builds natively on each architecture.

On Ubuntu, configure with `cmake --preset linux -D CMAKE_CXX_COMPILER=clang++-23`.
On Fedora, use `cmake --preset linux`. Then build and test:

```sh
cmake --build --preset linux
ctest --preset linux
```

The build produces `build/linux/compile_commands.json`. The library exports
`protoengine.core` from [src/core.cppm](src/core.cppm); the
[smoke test](tests/module_smoke.cpp) links the library and imports that module.
The standard library is still used through headers, not `import std;`.

### C++ checks

Use the `clang-tidy` and `clang-format` from the same LLVM release as your
compiler. Add `-D PROTOENGINE_ENABLE_CLANG_TIDY=ON` to the configure command
to run clang-tidy as part of the build, after CMake has scanned each
translation unit's module dependencies. Use a fresh build directory or a clean
build when enabling it for files that are already up to date.

The CI formatting check uses Clang 23. On Ubuntu, substitute `clang-format-23`
for `clang-format`.

```sh
clang-format --dry-run --Werror src/core.cppm src/triangle/*.cpp src/triangle/*.hpp tests/module_smoke.cpp
```

Use `clang-format -i` on those files to apply LLVM formatting.

### SDL3/Vulkan triangle

The [triangle app](src/triangle/main.cpp) uses SDL3 for events and passes its
native window handle to a pinned revision of NoGraphicsAPI's
[`petafab` branch](https://github.com/sebbbi/NoGraphicsAPI/tree/ee7545df613e9337c67088e2d2c7f3dd6c4f198e).
NoGraphicsAPI owns Vulkan device creation and presentation. The
[triangle shader](src/triangle/triangle.slang) selects three constant vertices by vertex ID.
The same app can preview a static glTF scene with a KTX2 base-color texture.
The [SMAA shaders](src/triangle/smaa.slang) use NoGraphicsAPI's texture and sampler heaps;
see the [implementation notes](docs/wayfinding/smaa-t2x.md) for the reference and conventions.

Install Git, the SDL3 development package, Vulkan 1.4.357+ headers and the Vulkan loader,
Python 3.9+, [Slang](https://github.com/shader-slang/slang/releases) 2026.14.1+,
SPIRV-Tools 2026.3+ (`spirv-val`), and Bash (Git Bash on Windows) for libktx's
build. The GPU and driver must support
[`petafab`'s Vulkan feature set](https://github.com/sebbbi/NoGraphicsAPI/blob/ee7545df613e9337c67088e2d2c7f3dd6c4f198e/docs/vulkan-support.md),
including mesh and task shaders. Use a Wayland or X11 desktop.

```sh
cmake --preset linux-triangle
cmake --build --preset linux-triangle
./build/linux-triangle/Debug/protoengine_triangle
```

Press **F** to toggle fullscreen.

Vsync is on by default. To disable FIFO pacing at launch, run:

```sh
./build/linux-triangle/Debug/protoengine_triangle --no-vsync
```

The default is `--aa=off`. Use `--aa=1x` for spatial SMAA or `--aa=t2x` for
two-phase temporal SMAA. Add `--animate` in any mode to move the scene horizontally.

All modes render into linear BT.709/D65 RGBA16F. After AA, the output pass
applies exposure, maps through GT7 in linear BT.2020, fits the result to the SDR
gamut, and writes linear values to the sRGB attachment. The default is fixed
`0 EV`; use `--exposure=1` to double the scene input to GT7. SDR uses the
250-nit reference curve to produce relative sRGB values. HDR output instead
keeps absolute luminance until the final encoding.
Use `--fixture=hdr --animate` to see the HDR steps, emissives, material spheres,
and moving stripe. `--fixture=sdr-patches` bypasses the scene mapping and shows
known display-linear SDR patches.

Run the deterministic Vulkan probe without a window:

```sh
./build/linux-triangle/Debug/protoengine_triangle --aa=off --hdr-probe
./build/linux-triangle/Debug/protoengine_triangle --aa=1x --hdr-probe
./build/linux-triangle/Debug/protoengine_triangle --aa=t2x --hdr-probe
```

The probe checks scene and resolved HDR values, repeatability, motion and a
history reset. It compares Slang against Polyphony's GT7 reference through a CPU
oracle and checks every pixel of the fixture against the final SDR transform.
Use `--hdr-probe=/existing/directory/name` to save raw scene, resolved,
display-linear (RGBA16F), and encoded (RGBA8 sRGB) readings plus metadata.
The metadata records the GPU and any explicit Vulkan ICD selection; the
pinned backend does not expose a driver version.
The motion probe also logs the sample left behind by the stripe: T2x can retain
history where the stripe reveals the background; the explicit reset must clear it.

#### HDR output and calibration

SDR is the default. Use `--output=scrgb` for signed FP16 or `--output=hdr10`
for 10-bit BT.2020/PQ. A request falls back to SDR if the surface does not offer
its format and color space together. Check the log for the pair actually used;
advertised HDR input support does not prove that the display is running in HDR.

```sh
./build/linux-triangle/Debug/protoengine_triangle --fixture=hdr-patches --output=hdr10
./build/linux-triangle/Debug/protoengine_triangle --fixture=hdr --output=hdr10 --peak-nits=600
```

In the first command, **1–7** select black, 0.01, 80, 100, 203, 600, and
1,000 nits, **8** selects the UI white reference, and **9** selects the known
peak if available. **Space** switches between 10% and full-window coverage;
**F** still toggles fullscreen. Use `--patch-nits=N` for an exact patch to
measure. The window title shows the requested stimulus, or explicitly says
SDR fallback; it does not report a measurement.

In the second command, replace `600` with the measured small-window peak of the
display you start on. Windows can also supply a peak through SDL when desktop
HDR is enabled. A normal HDR scene needs a peak in GT7's 250–10,000 nit range;
the patch fixture bypasses GT7 and can run without this value. Set scene white
with `--exposure` separately. `--ui-white-nits` overrides the reference patch,
and `--full-frame-nits` and `--black-nits` log separate measurements without
changing the tone curve. The offscreen probe also checks the HDR encoders and,
with a capture prefix, saves their absolute patch buffers.

To display the bundled textured cube or preview another asset:

```sh
./build/linux-triangle/Debug/protoengine_triangle --model
./build/linux-triangle/Debug/protoengine_triangle --model=path/to/scene.glb --aa=1x
```

Hold the left mouse button and drag to orbit the camera around the model.
Drag horizontally to circle it or vertically to move above and below it.

The preview loads the default scene (or the first scene) in a `.gltf` or `.glb`,
applies node transforms, and fits the triangle meshes into a depth-tested
perspective view. It shows opaque base-color factors and optional KTX2 base-color
images; this is not a PBR renderer. [cgltf](https://github.com/jkuhlmann/cgltf)
reads the scene and [libktx](https://github.com/KhronosGroup/KTX-Software)
transcodes Basis Universal textures selected by `KHR_texture_basisu` to sRGB
RGBA8 for upload, including their stored mips. Top-left 2D RGBA8 KTX2 images can
also be uploaded without transcoding. Images may be external or embedded.
PNG/JPEG base-color images, transparency, compressed geometry, skins,
animation, and other material channels are outside this preview's scope.
Without `--model`, the original triangle still runs.

The model preview uses the [Qwantani Moon Noon](https://polyhaven.com/a/qwantani_moon_noon)
sky from Poly Haven (CC0) as a background, not as lighting. Its bundled KTX2
uses six 512×512 packed HDR faces with a full mip chain. The renderer uploads it
once and samples it only where the model leaves the background visible.
To regenerate the asset offline with FFmpeg (including `ffprobe`) and KTX-Software
4.4.2 on `PATH`, run:

```sh
python3 src/triangle/skyboxes/convert_exr.py qwantani_moon_noon_4k.exr src/triangle/skyboxes/qwantani_moon_noon.ktx2
```

`petafab` requests mailbox presentation on Wayland (still synchronized to
compositor scanout) and immediate presentation on X11 and Windows. The
requested mode must be available on the current surface.

On Ubuntu, pass `-D CMAKE_CXX_COMPILER=clang++-23` at configure time.
If `slangc` is not on `PATH`, pass `-D NOGRAPHICSAPI_SLANGC=/path/to/slangc`.
The build fetches pinned NoGraphicsAPI, cgltf, and KTX-Software sources and uses NoGraphicsAPI's compiler helper
to validate and package both Vulkan shader variants. Keep the generated
`shaders/`, `models/`, and `skyboxes/` directories next to the executable. No shader compiler
runs at startup.

## Windows (x64)

The Windows preset is set up for CMake 4.4+, Ninja 1.11+, and an LLVM 19.1+
installation on `PATH`: `clang-cl`, `clang-scan-deps`, `lld-link`,
`llvm-lib`, `llvm-rc`, and `llvm-mt`. It targets the Microsoft ABI but does
not use `cl.exe` or `link.exe`.

Use [xwin](https://github.com/Jake-Shadle/xwin) to provision the Microsoft CRT
and SDK. This command can be run on Linux, adding `--disable-symlinks` if
copying the result to Windows:

```sh
xwin --arch x86_64 splat --use-winsysroot-style --preserve-ms-arch-notation --output .xwin-cache/sysroot
```

On Windows, point `XWIN_ROOT` at that sysroot and use the Windows preset:

```powershell
$env:XWIN_ROOT = (Resolve-Path .xwin-cache/sysroot).Path
cmake --preset windows-x64
cmake --build --preset windows-x64
ctest --preset windows-x64
```

The preset can also configure a Windows cross-build from Linux with
`XWIN_ROOT` set to the absolute sysroot path. Run its executable on Windows.
The SDK files are not included in this repository. Linux is the initial CI
target; the Windows build and runtime paths still need verification.
To build the triangle there, install the same graphics dependencies and pass
`-D PROTOENGINE_BUILD_TRIANGLE=ON` to the Windows configure command.

## License

[MIT](LICENSE)
