# ProtoEngine: from step zero to a measurable Vulkan demo

The [GitHub Wayfinder map](https://github.com/AFCMS/ProtoEngine/issues/1) is canonical for issue status and decisions. This local overview pairs it with the learning roadmap.

## Destination

Deliver a learning and implementation path to a measurable native glTF renderer. Prioritize Linux x64 and ARM64, with Windows x64 as a target. The first artifact has no C# scripting or editor UI. The owner should be able to rebuild it, explain its architecture, and reproduce its results without Codex.

## Notes

- Start with a library plus thin CLI and SDL3 hosts. An editor app is the destination for the engine, not a prerequisite for the first useful renderer.
- Owner requirements: modern C++ modules and LLVM on both platforms; xwin-provisioned Microsoft CRT and SDK on Windows; SDL3, Vulkan and Slang; modern devices only; GitHub CI; MIT license and open interchange standards where practical.
- Prioritize frame time, temporal stability, and visual fidelity. Prefer comparable captures and traces over feature count. Keep hardware model, driver, environment and measurement assumptions explicit.
- Preserve the later goals: calibrated HDR, offline screenshots and video, editor and runtime plugins, optional .NET scripts, a plugin-based MCP interface, vendor upscaler integration, and possible OpenXR. These are not requirements for the first checkpoint.
- [Learning roadmap](learning-roadmap.md) connects each hands-on exercise to an implementation milestone. The research notes below record source evidence, not owner decisions.

## Decision status

The first artifact, MIT license, Linux priority, and Windows Clang/xwin direction are owner decisions. Windows toolchain viability, the hardware floor, and the graphics backend still need evidence. See the [GitHub map](https://github.com/AFCMS/ProtoEngine/issues/1) for the decision index.

## Not yet specified

- Once both hosts can consume the same scene, decide how a project owns assets, edits, scene state, and packaged runtime data.
- Once a real render workload exists, decide when async work, a render graph, streaming, or a more specialized scene representation earn their cost.
- Decide the product's calibrated HDR targets and the first reference display/OS combinations after the output probe. Define the offline quality and export matrix after the first scene.
- Decide plugin packaging, compatibility support, hot reload, editor framework, and MCP write permissions after there are concrete consumers and commands. The first MCP tools should report useful data without writing engine state.
- Revisit OpenXR session, compositor, format, and runtime choices once there is a renderer to feed and an open runtime/device pair to verify.

## Out of scope

- Production engine implementation during wayfinding.
- Editor feature parity with existing engines, broad hardware compatibility, new platforms beyond Linux/Windows, and SDK integrations that are necessary to run the core.
- Adopting someone else's renderer, whole engine, or shader implementation without comparing the smallest relevant path and checking the pinned source's license.

## Decision tickets

An arrow in the dependency sketch runs from blocker to blocked. Open tickets and their status live on GitHub.

```mermaid
flowchart LR
    M["Choose the first checkpoint"] --> W["Prove the two-platform build"]
    C["What does Clang-only mean on Windows?"] --> W
    L["Choose the project license and dependency rule"] --> W
    W --> R["Choose raw Vulkan or an SDL-adapted fork"]
    N["What can we reuse from NoGraphicsAPI?"] --> R
    H["Establish a real-hardware acceptance matrix"] --> R
    R --> P["Choose the first PBR and output baseline"]
    V["What do the visual references actually require?"] --> P
```

| Decision ticket | Research |
| --- | --- |
| [Choose the first checkpoint](https://github.com/AFCMS/ProtoEngine/issues/2) | |
| [What does Clang-only mean on Windows?](https://github.com/AFCMS/ProtoEngine/issues/3) | [Toolchain](toolchain.md) |
| [What can we reuse from NoGraphicsAPI?](https://github.com/AFCMS/ProtoEngine/issues/4) | [Graphics foundation](graphics-foundation.md) |
| [What do the visual references actually require?](https://github.com/AFCMS/ProtoEngine/issues/5) | [Visual quality](visual-quality.md) |
| [Choose the project license and dependency rule](https://github.com/AFCMS/ProtoEngine/issues/6) | |
| [Establish a real-hardware acceptance matrix](https://github.com/AFCMS/ProtoEngine/issues/7) | |
| [Prove the two-platform build](https://github.com/AFCMS/ProtoEngine/issues/8) | |
| [Choose raw Vulkan or an SDL-adapted fork](https://github.com/AFCMS/ProtoEngine/issues/9) | |
| [Choose the first PBR and output baseline](https://github.com/AFCMS/ProtoEngine/issues/10) | |
