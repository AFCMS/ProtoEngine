# ProtoEngine learning and implementation roadmap

**Start with a build you can explain, then a frame you can measure.** The first deliverable is a native glTF renderer, without an editor UI or C# scripting. Start on Linux; the first graphics exercise is smaller: one triangle, one window, one saved frame. The [Wayfinder map](map.md) tracks the remaining decisions.

## What exists today

The [starter project](../../README.md) has an MIT license, a C++23 module library, and a smoke test. The [CI workflow](../../.github/workflows/ci.yml) targets native Linux x64 and ARM64. The optional [SDL3 triangle](../../README.md#sdl3vulkan-triangle) uses pinned NoGraphicsAPI `petafab` and offline Slang shaders. Drawing, resizing, and shutdown were verified on the RTX 5090 with Wayland and X11. The Windows x64 preset uses Clang and xwin-provisioned CRT/SDK files; its build and runtime paths are not verified yet.

## Work in short, reviewable sessions

Timebox each new subject to one or two focused sessions. If a probe overruns, stop changing code and record the precise failure: command, expected result, observed result, and next experiment. Do not paper over a toolchain requirement just to make CI green.

1. **Learn one idea.** Read the narrow reference section. Predict what a small experiment should do and how it should fail.
2. **Implement one observable change.** Ask Codex to explain the data flow, resource ownership, failure path, and alternatives before writing a large diff. Keep the diff small enough to walk through together.
3. **Prove it yourself.** Rebuild, run, vary one input, and explain the result back in your own words. Keep the commands, evidence, and limitations alongside the code. For a hard-to-reverse trade-off, record an ADR once you choose.

For each step below, ask Codex for a walkthrough and a small exercise before requesting the implementation. A passing test is useful evidence; it does not replace understanding how the work happens.

## First checkpoint: learn, then build

| Step | Learn and try by hand | Implement after the exercise | Evidence to keep |
| --- | --- | --- | --- |
| **0. Establish the baseline** | Trace compiler → object → linker → executable → runtime dependencies. Inventory the actual test systems. | Keep the selected MIT license and Linux-first Clang presets. Check licenses before importing third-party code or assets. | Tool versions, real hardware/driver reports, and exact clean-build commands. |
| **1. Build on two platforms** | Trace the named C++ module and its consumer. Change the interface, then the implementation, and see what rebuilds. Inspect a Windows executable's imports. | Use the library, executable and CTest smoke test. Exercise clean and incremental Linux builds first, then verify the Windows preset. Prove project modules first; test `import std;` separately. | Reproducible build and test outputs; compiler, linker and runtime imports match the agreed policy. See [toolchain research](toolchain.md). |
| **2. Draw and save one triangle** | Follow one frame from SDL events through acquire, submit and present. In a separate offscreen run, render to an image and copy back to CPU memory. Explain what each fence/barrier protects and when an allocation can be reused. | Build a thin SDL3 viewer and an offscreen CLI host using the same Vulkan/Slang render code. Use one graphics queue where practical; handle resize, minimize and shutdown, and show why unsupported devices were rejected. | Validation-clean acquire/present and repeated resize, a saved image from the offscreen host, and a trace or annotated capture that identifies the work. |
| **3. Make the backend decision** | Read the NoGraphicsAPI position and trace the equivalent frame in pinned upstream code. Identify what the API removes and where synchronization, lifetimes and device assumptions still live. | Timebox the comparison: native Vulkan with NoGraphicsAPI-inspired conventions versus the smallest viable SDL3 port of `petafab`. Keep inputs, outputs, compiler settings and timing conditions comparable. | A short comparison with capability reports, validation results, CPU/GPU timings, patch diff and license notes. Choose the simplest path that meets the bar; see [graphics foundation research](graphics-foundation.md). |
| **4. Finish one measured glTF scene** | Learn glTF transforms, indexed geometry, color vs data textures, metallic-roughness materials, and scene-linear shading. Move a camera on a fixed path and compare a familiar reference scene. | Load a small, licensed asset and explicitly document the subset supported. Add a camera, lights, depth, a documented SDR output transform, one screenshot command, and structured timings. Capture several frames offscreen with identical scene, camera, size, seed and fixed time step. | Both hosts render the scene on both OSes where supported; screenshots compared with a documented tolerance, repeatable CLI invocation, capability checks and a baseline timing report. Add KTX2 when one texture path proves the need. |

### Backend recommendation to test, not a decision

Start the learning path in raw Vulkan with a **small ownership boundary**, not a generic multi-API abstraction. It makes the dependencies and lifetime rules visible and leaves a straight line from the Vulkan specification to the code. Carry over NoGraphicsAPI ideas only where the trace supports them: a simple frame schedule, explicit GPU addresses or bindless resources when the feature set warrants them, and a small set of resource lifetime rules. Do not add a queue, staging scheme, or abstraction simply because a reference project uses it.

Try `petafab` with SDL3's native window handles before patching it. It adds Linux window support and a descriptor-buffer path, but still requires Vulkan 1.4, mesh and task shaders, and its own upload memory contract. Both inspected branches reject MinGW, so an SDL bridge alone does not solve a strict LLVM-MinGW Windows build. The fork wins only if its license, toolchain, device floor, and small integration delta fit the project and it reduces maintenance or measurably improves performance without hiding the rules you want to understand. A result on one fast GPU is a data point, not the hardware floor. Use [Vulkan Profiles](https://docs.vulkan.org/guide/latest/vulkan_profiles.html) as background; publish the actual required features and limits and reject devices with a specific explanation.

### Target seams, not classes or directory commitments

```mermaid
flowchart LR
    Demo["SDL3 viewer"] --> Core["Engine library: scene, time, render inputs"]
    CLI["Offscreen CLI"] --> Core
    Editor["Later editor"] --> Core
    Core --> Render["Vulkan + Slang"]
    Render --> Present["Display output"]
    Render --> Capture["Image / video capture"]
    Core --> Data["Diagnostics and command interface"]
    Data --> MCP["Optional MCP adapter"]
```

An SDL window should not be required to render a frame. Use a scene-linear render target before either display conversion or capture. Keep graphics lifetimes inside the renderer and give both hosts the same scene/time interface. A frame graph, ECS, and background asset system can wait until the scene workload exposes a scheduling, ownership or performance problem worth solving.

## How to measure progress

- **A reproducible run:** record revision, build type, GPU/driver, resolution, quality settings, fixed camera path, frame count, warm-up, VSync/present mode, and validation status. Capture pass and frame CPU/GPU timings separately; CPU and GPU timelines overlap, so their times are not simply added. Report p50/p95/p99 frame times and note stutters or bandwidth/memory changes, not just average FPS. At 60 Hz one refresh interval is 16.67 ms; choose an actual test target and performance budget after the baseline.
- **A temporal test:** save a short fixed sequence with motion, edges, specular highlights, and newly revealed surfaces. Compare stills and sequences; look for shimmer, ghosting, and exposure clipping. Use consistent color conversion for comparisons. CPU software render or CI can check a path or tolerance, not predict GPU frame rate or verify HDR.
- **A split CI strategy:** hosted Linux/Windows jobs compile and run CPU tests; a pinned software Vulkan path can smoke-test offscreen correctness if it supports the required features; run driver, presentation, visual, and timing tests separately on real GPUs. Test HDR in an actual supported display session. No GPU or HDR result is implied by a green hosted build. [GitHub runner reference](https://docs.github.com/en/actions/reference/runners/github-hosted-runners)
- **Agent-readable results:** start with versioned JSON/CSV for capability reports and benchmark summaries, and add trace capture when needed. Use debug object/pass names so a captured frame can be read against the code. [Tracy](https://github.com/wolfpld/tracy) is an option for deeper frame profiling; a first baseline does not need it.

## After the first checkpoint

Work in this order where possible, and add each feature as a toggle or separate output path so its cost is measurable.

1. **HDR and offline outputs.** Learn the difference between scene-linear lighting, display mapping and the display's transport encoding. Preserve an untone-mapped linear image for offline work. Implement explicit SDR and HDR transforms from the same render result, then verify negotiated surface format/color space, metadata where applicable, tone/gamut mapping, and nits on the actual displays on each OS. Measure a ramp, color patches and highlight rollover. Start offline delivery with a fixed-timestep image sequence; add a video encoder adapter only after frame timing, readback and color tags are correct. Lossless PNG is useful for SDR checks; OpenEXR is a candidate for linear HDR frames, AV1/Opus in a suitable container for open video/audio delivery. Verify encoder availability, licenses and HDR metadata rather than treating a format name as a distribution guarantee.
2. **Visual experiments.** Keep conformant glTF metallic-roughness as the baseline. Compare the GT7 display mapping and the Callisto BRDF separately; an alternate BRDF is not automatically equivalent to the glTF material convention. Compare SMAA T2x to no AA and a spatial path in fixed motion sequences. Preserve jitter, depth, motion-vector convention, exposure, and history-reset signals so later upscalers can consume an explicit frame contract. Do not make DLSS, FSR or XeSS dependencies of the core. See [visual quality research](visual-quality.md) for what the references do and do not establish.
3. **Editor, runtime plugins, and scripting.** Start by deciding what a concrete editor action (e.g. open a scene and edit one transform) needs that a demo app does not. Make the editor a client of the runtime, not a dependency of shipping games or the CLI. Keep built-in extensions statically integrated until a dynamic plugin is justified. For dynamic plugins, prototype a versioned C interface with opaque handles, explicit allocator/ownership rules, capability queries and a shutdown contract; C++ modules are not a stable dynamic-plugin ABI. Evaluate C# through the official .NET hosting stack on both OSes without weakening the core's toolchain choice or letting managed calls into the render inner loop.
4. **Agent integration.** Reuse the same diagnostics and typed commands the CLI/editor use. Start with an optional, local MCP adapter that exposes build/capability information, scene metadata and recorded timings; it should not need direct renderer memory access. Add state-changing commands only when the editor already has predictable validation, auditability and undo for the same operation. Keep build steps, command schemas, subsystem boundaries, ADRs and small reproductions in repo Markdown so a human and an agent can start from the same evidence. [MCP transport specification](https://modelcontextprotocol.io/specification/latest/basic/transports)
5. **OpenXR as a later proof.** Keep view and output selection independent from SDL presentation. When ready, demonstrate an open-source runtime on actual target hardware, with explicit frame timing, swapchain formats, multiview/stereo, and device/runtime compatibility. The [OpenXR API](https://www.khronos.org/openxr/) is a standard; using it alone does not guarantee open drivers or a non-proprietary runtime on either OS.

## Start here

Use your first 45–60 minutes for the Linux module exercise. No GPU setup is needed.

1. Read the [CMake module scanning overview](https://cmake.org/cmake/help/latest/manual/cmake-cxxmodules.7.html#scanning-control). Explain the difference between a module's compiler interface artifact and the object code the linker needs.
2. Read the [module](../../src/core.cppm), its [consumer](../../tests/module_smoke.cpp) and the [build definition](../../CMakeLists.txt). Trace the exported function from declaration to invocation.
3. Configure and run the [Linux preset](../../README.md#linux-x64-and-arm64), adding `--verbose` to the build command. In an exercise copy, predict what will rebuild after changing the function body and after renaming the export. Try both, then explain any difference between your prediction and the observed build log.

Repeat the proof on Windows with the chosen CRT/toolset policy, not a rewrite. You can learn Vulkan on Linux while that probe is pending; keep the two-platform build and dependency audit as evidence needed for the checkpoint. Use the [Vulkan Guide](https://docs.vulkan.org/guide/latest/) and the [Slang compilation guide](https://docs.shader-slang.org/en/stable/external/slang/docs/user-guide/08-compiling.html) to trace one shader and one frame rather than reading the whole specifications.
