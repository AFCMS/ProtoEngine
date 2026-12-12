# ProtoEngine

ProtoEngine's first deliverable is a native glTF renderer, without an editor UI
or C# scripting. This checkout starts with a C++23 library and a smoke test that
imports its named module. Rendering dependencies are not needed yet.

## Linux (x64 and ARM64)

Linux support is limited to the latest [Ubuntu LTS](https://ubuntu.com/about/release-cycle)
and stable Fedora releases still maintained upstream. The
[CI matrix](.github/workflows/ci.yml) covers these releases on both architectures:

| Distribution     | CI toolchain                                                     |
| ---------------- | ---------------------------------------------------------------- |
| Ubuntu 26.04 LTS | Clang 23 from [LLVM's package repository](https://apt.llvm.org/) |
| Fedora 44        | Fedora's Clang 22                                                |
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
clang-format --dry-run --Werror src/core.cppm tests/module_smoke.cpp
```

Use `clang-format -i` on those files to apply LLVM formatting.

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

## License

[MIT](LICENSE)
