# RosePan

A PC port of Rule of Rose (PS2, US `SLUS_214.48`), reconstructed function by function from the retail
executable into C++ on a PS2-SDK platform layer -- after MioPan (Fatal Frame 2) and ReiPan (Fatal Frame 3).

- The game's executable and data are not distributed: dump them from your own disc (the ELF goes at the
  repository root).
- How the work is done: `.claude/skills/rosepan-port/SKILL.md` (one translation unit per session, the
  tools in `tools/reverse/`, the references next to the skill).
- Progress: `.claude/skills/rosepan-port/references/status.md` (generated) and `progress/` (one
  screenshot per finished unit).

## Building on Linux

Needs a C/C++ compiler, CMake, Make, Git and SDL3's system development packages; the dependencies are
fetched during the build. FFmpeg is built from source with only what the movies use (the MPEG-2 decoder,
its parser and colour conversion) and linked statically.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DROSEPAN_COMPILE_SHADERS=OFF
cmake --build build -j
```

The executable is `build/RosePan/RosePan`.

## PlayStation 5 (experimental)

RosePan cross-builds for a jailbroken PS5 as a native title folder that
[ShadowMount+](https://github.com/drakmor/ShadowMountPlus) can mount, the way ReiPan-PZ's and
MikuPan's PS5 builds do. It renders with SDL_GPU's Vulkan backend on
[PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan)'s RADV, Mesa's AMD Vulkan driver ported to
the console, which is linked into the title. SDL3 gets the console's own video, audio and
controller drivers from `ps5/sdl`. This is early work, and there is no PS5 release yet.

What you need, on Linux or WSL2:

- `cmake`, `ninja-build`, `meson`, `git`, `curl`, `unzip`, `python3`, and
  [LLVM 22](https://github.com/llvm/llvm-project/releases) (RADV built with an older Clang does not
  link into a title).
- PS5_Vulkan with its RADV release archive built, by its own instructions: it fetches its payload
  SDK fork and builds RADV from [PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa)
  (`tools/build-radv.sh release`). Its OpenCL kernel compiler is a host tool built against the host's
  LLVM, so the host also needs LLVM's development files with libclc and the SPIR-V translator (on
  Ubuntu 24.04: `llvm-18-dev libclang-18-dev libclc-18-dev libllvmspirvlib-18-dev`), with
  `LLVM_CONFIG` unset for that step. Then build its converter and `libc.prx`:

  ```sh
  bash PS5_Vulkan/tools/rebuild-libc.sh
  ```

  That gives `.deps/native/radv-release/lib/libvulkan_radeon.ps5.a`,
  `build/runtime-shim/ps5-native-tool` and `runtime/libc.prx` inside PS5_Vulkan. Nothing from your
  console is needed. Known-good pins: PS5_Vulkan `7f492b4`, PS5_Mesa `1ba9874`, PS5_PayloadSDK
  `b83202b`.

Then configure and build with PS5_Vulkan's SDK and LLVM 22. The checked-in SPIR-V shaders are used:

```sh
export LLVM_CONFIG=<LLVM 22>/bin/llvm-config
cmake -B build-ps5 -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=<PS5_Vulkan>/.deps/native/ps5-payload-sdk/toolchain/prospero.cmake \
      -DROSEPAN_PS5_VULKAN_DIR=<PS5_Vulkan> \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo -DROSEPAN_COMPILE_SHADERS=OFF
cmake --build build-ps5 --target RosePan
```

`LLVM_CONFIG` has to be set in every shell that builds, or the link looks for an older LLVM. If
SDL's patch step fails (CMake 3.28 quotes it differently), apply the three `ps5/patches/*.patch` to
an SDL `release-3.4.12` checkout yourself and pass it with `-DFETCHCONTENT_SOURCE_DIR_SDL3=<it>`.

The title folder is written to `build-ps5/app/PPSA39395`. Copy it to `/data/homebrew/` (or
`homebrew/` on a USB drive) for ShadowMount+ to mount. Copy the root of your own disc (US
`SLUS-21448`) into `/data/RosePan/`: the `DATA` folder, `MOVIE`, `MODULES` and `IOPCONF.CNF`
beside them; the rest of the root does no harm. It is found when the title starts, and names are
matched ignoring case. The game reads loose files, not a disc image.

`rosepan.ini`, the memory card, `rosepan.log` and, after a crash, `crash.log` also go to
`/data/RosePan/`. If the title cannot write there, they go to its own `/download0/RosePan/`
instead. The title reports starting, a missing game and stopping as PS5 notifications, and the game
pauses, sound included, while the home screen is up. L3 with R3 shows and hides the overlay's bar,
as F1 does on a PC (L3 with R1 works too); while one of its windows has focus the game ignores the
controller. The desktop-only options (window, resolution, graphics API, HDR, mouse, keys) are still
shown on the console for now.

| Option | Default | Meaning |
|---|---|---|
| `ROSEPAN_PS5_TITLE_ID` | `PPSA39395` | `PPSA` plus five digits; must be unique on the console |
| `ROSEPAN_PS5_CONCEPT_ID` | `39395` | Five digits |
| `ROSEPAN_PS5_CONTENT_SUFFIX` | `ROSEPANPROSPERO1` | 16 characters `A-Z` or `0-9` |
| `ROSEPAN_PS5_TITLE_NAME` | `RosePan PS5` | Name on the home screen |
| `ROSEPAN_PS5_BACKGROUND` | (none) | A 16:9 picture (PNG or JPEG) for the home screen and launch screen; converted to `sce_sys/pic0.dds` and `pic1.dds` (3840x2160 BC7). Needs Python with numpy and Pillow. Use art you may redistribute if you share the title folder |
| `ROSEPAN_PS5_LAUNCH_BACKGROUND` | the background | A different picture for the launch screen |
| `ROSEPAN_PS5_BUILD_LABEL` | `RosePanPS5-dev` | Build name in the start-up notification and the log |

Keep the built `build-ps5/RosePan/RosePan` (the symbols ELF) for every title folder you hand out:
`crash.log` gives addresses that only that exact build can turn into function names
(`llvm-symbolizer --obj=<it> <address - slide>`).

See `ps5/NOTICE.md` for where the PS5 support files come from.

## Releases

Every push to `main` that changes what ships (`src/`, `resources/`, `extern/`, `cmake/`, `CMakeLists.txt`)
becomes the next patch release: `.github/workflows/Release.yml` takes the highest `vX.Y.Z` tag, adds one
(`v0.0.1` first), builds both platforms and publishes the zips under the new tag. Docs and tooling pushes
release nothing, and a failed build leaves its number unused. To raise the minor or major number, run the
workflow by hand (Actions > Release > Run workflow) and pick the part.

| zip | built with |
|---|---|
| `RosePan_windows_vX.Y.Z.zip` | MSVC on `windows-latest`, static CRT, MioPan's prebuilt FFmpeg |
| `RosePan_linux_vX.Y.Z.zip` | gcc-14 in Valve's Steam Runtime 3 SDK (Steam Deck; glibc 2.31 or newer), minimal FFmpeg from source |

The version is in the log banner (`dev` for any other build).
