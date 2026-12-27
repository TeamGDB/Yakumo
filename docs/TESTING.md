# Testing

## Automated

- **GE replay lifetime** (`mhp3rd_media_hle_tests`, `mhp3rd_renderer_ui_tests`) checks that 128 synthetic END lists, each followed by a flip, finish without retaining any replay runs in a renderer-disabled build with HUD layout enabled. The renderer suite checks that a rendered frame remains available for HUD and photo replay, that capture stops when the renderer shuts down mid-frame, and that the next headless flip drops both the partial and previous recordings.

- **Combat information** (`mhp3rd_monster_state_tests`, `mhp3rd_damage_numbers_tests`, settings and renderer/UI suites) uses synthetic guest memory and the production dispatch wrapper to check local collision ownership, independent original-function execution, actual per-part damage accumulation, history bounds/expiry and camera projection. HP tests cover Off / Large Monsters / All Monsters, forty large species and every small species independently of their slots within the twenty-slot manager, dead/other-area rejection, stable ordering, all panel counts, 50-200% panel scaling, 10-100% opacity, picture bounds and invalid values. They also verify that position, scale and opacity persist. Real UI tests exercise damage number sizing at 50%, 100% and 200%, the disabled slider, independent settings, defaults, panel dragging after resizing, the actual scale and opacity rows, presets, fine adjustment, size/position resets and editor close behavior. `mhp3rd_renderer_ui_tests --combat-overlay` retains a synthetic editor capture. Game data is not required. Actual local-hit attribution, hit placement and interface/area transitions still require gameplay checks; projectiles, bombs, multiplayer and physical touch are separate device scenarios.

- **Barioth encounter tools** (`mhp3rd_debug_tools_tests` and
  `scripts/ci/test_encounter_benchmark.py`) use synthetic RAM, model headers,
  observations and bounded owned child processes. They cover real quest
  departure contracts, initial-area/capacity/lifetime guards, valid and invalid
  model/actor/camera state, landing/relocation, stable readiness, deadlines,
  cancellation, network guard closure, cleanup and non-overlapping frame
  collection. The private [combat benchmark](DEVICE_TESTING.md#barioth-encounter-performance)
  supplies separate real-game evidence. Public tests contain no game models,
  archives, saves or performance pass/fail thresholds.

- **Adaptive touch input** (`mhp3rd_adaptive_attack_tests`, settings and renderer/touch UI suites) uses synthetic contacts and actual SDL fingers to check delayed primary selection, four directions, latched gestures, short-tap sampling, one-finger ownership, cancellation, invalid coordinates/timestamps, analog-only lateral output, independent settings/editor resets, layout cycling, weapon-change release and fallback when equipment is unknown. Separate Adaptive arrangement tests cover floating/fixed movement, D-pad hiding without movement loss, item tap/swipe/vertical-camera ownership, FIFO item selection through L + Square/Circle with a quest-rule edge-counting oracle, L preparation counted only on actual game reads, short and repeated taps, rapid swipe reversals/repeats, queue overflow/drain/wrap, release-before-use, kept-open selection without another preparation, pending-input cancellation, independent movement/R input, SDL-to-pad integration, overlapping-button priority, hidden-HUD fallback, moved-HUD cancellation, bounded contacts and short/long/canceled item releases. HUD geometry tests verify window-space mapping, letterboxing, Fill, scaling, offsets and clipping. No game data is used. Visual cap tests check neutral/off-centre starts, recognition feedback, all four directions, latched-direction consistency after reversal, pulse expiry and cancellation without changing PSP input. The touch UI suite captures a six-state selector reference sheet. First gameplay target is Long Sword: check attacks after drawing/sheathing, combos, scene changes, physical touch, menus and multiplayer. Check sideways fade slashes after an attack and the backward fade slash from idle; do not treat combo restrictions as failed gestures. On a physical device also move/scale the item HUD, test tap/swipe input at its new position, hide/show it, switch aspect ratios and verify the fallback and overlapping attack buttons. Synthetic tests do not certify the real quest HUD linkage or touch hardware. Long Sword main-selector availability has bounded transition/window and unknown-state coverage. Separate sprint/evade tests cover independent contacts, release, drift, posture changes and custom bindings. Sword and Shield tests cover Select spin, neutral-touch Circle during held movement and its release pulse, cancellation and movement restoration. Drawn SnS item taps and the separate sheath control are checked through the actual SDL pad path, including cancellation, pulse expiry, posture/weapon changes, custom bindings and one-item swipe behavior. Rendered geometry distinguishes the item symbol from sheathing. Shield tests cover larger hit targets, editor geometry, custom scaling, posture/context changes and upward motion retaining guard. Arrow geometry verifies external placement, unavailable-direction suppression, outline contrast and gold selection at low opacity. GS tests cover native kick, upward charge release before the hold threshold, captured guard, independent analog and guarded main input through SDL. Hammer/DB tests also cover unassigned gesture cancellation, captured charge drift and immediate release, sampleable mode taps, separate evade, native movement preservation, state-change cancellation and gesture hints through real SDL/rendering. All twelve profiles have synthetic input coverage. Gameplay still requires device validation. Ranged tests cover actual-read-counted L preparation, one-ammo-per-swipe, cancellation, coating taps, exclusion of attack/evade during selection, aim-camera ownership, moved-HUD independence, posture changes and custom bindings. SDL checks weapon selection and Bow coating requests. Drawer commands are tested for commit-on-release, cancellation and dragging away; hiding the item surface must leave Square reachable. Renderer captures distinguish item use from sheathing on the fallback strip.

- **Equipped weapon state** (`mhp3rd_weapon_state_tests`, `mhp3rd_equipment_models_tests` and `mhp3rd_media_hle_tests`) checks all twelve storage kinds, equipment ID/class changes, unavailable and reloaded characters, exact/truncated memory ranges, read-only behavior and publication through original display flips. No game data is used. Actual weapon changes at the item box, scene transitions, multiplayer and Android gameplay remain manual checks; the separate validated quest-actor posture reader supplies drawn/sheathed state, and validated Long Sword follow-up windows.

- **GPU compatibility notification** (`mhp3rd_gpu_compat_notice_*`) uses the real SDL/Vulkan/ImGui renderer with public triangles. Cases cover explicit On, healthy Auto, Off, automatic fallback after a failed startup self-test or pipeline and after a refused pipeline in play, plain-shader retry under Off, and notification opt-out. Tests inspect rendered text and geometry, input/focus flags, single consumption and expiry; startup notifications are included in diagnostic window captures. The main menu suite verifies the restart marker, performance warning, active-mode description and unchanged runtime mode when editing the saved choice. No game data is needed.

- **Renderer/UI mouse isolation** (`mhp3rd_renderer_ui_tests`) explicitly seeds a previous touch source before clicking a real installed-mod row. Synthetic mouse movement/buttons are tagged before enqueueing, so ImGui's touch-event trickling cannot defer their press/release beyond the two-frame contract. The test asserts the observed press/release and the actual details screen, then imports and replaces public synthetic mod files through the real UI.

- **Editable PSP touch controls** (`mhp3rd_touch_tests`, `mhp3rd_settings_tests` and `mhp3rd_touch_ui_tests`) use synthetic placements and SDL fingers to check safe-area coordinates, relative size percentages across screen shapes/insets, click-versus-drag preservation, visibility, independent PSP/Action settings, combination insertion/removal and capacity, simultaneous button ownership, D-pad toggling and release, virtual R3 button/movement/camera bindings in Camera/D-Pad/Off modes and cancellation, and floating/fixed sticks. The UI mode also exercises both editors and retains a synthetic window capture in the printed temporary directory. These public tests require no game data. Actual Android touch hardware, haptics and gameplay remain separate manual checks.

- **Automatic device suite** (`profiles/mhp3rd/tools/device_suite.py`) runs the ten standard pre-release categories against private copied game/save/language fixtures. [DEVICE_SUITE.md](DEVICE_SUITE.md) maps their independent state, file, pixel and PCM assertions and documents the single command. Its public Python regressions cover changed outcomes, bounded real synthetic child sessions, language/image restoration, paired ownership and cleanup, readback identity, timing calibration and reservation phase/history enforcement. Run them with `python3 -m unittest discover -s scripts/ci -p 'test_device*.py'`; the normal full Python suite includes them. Native debug/text tests reject invalid observed actor, scene, text and loader ranges, and verify original-language blocks without treating missing keys as runtime failure. These public synthetic contracts do not establish real-device gameplay coverage. Unsupported or unfinished device subchecks remain NOT TESTED.

- **Renderer and UI fixtures** (`mhp3rd_renderer_ui_tests` and its compatibility, legacy and checked variants) use public synthetic frames, guest memory and SDL virtual controllers. Tests select keyboard/gamepad input through SDL events, isolate scripted UI mouse coordinates from the desktop cursor, close mapping-file readers before replacing files on Windows, and configure both SDL and the executable's CRT environment so diagnostic flags reach the real host code. Menu text entry waits at most sixteen frames for queued input to be consumed between editing steps; disabling mouse interaction alone does not prevent cursor events from delaying ImGui's keyboard/text queue. The menu checks include returning from Layered Armor to QoL without closing the menu, changing the moved settings and editing the hunter name after gamepad navigation. Input-script, UI lifecycle and bounded texture-cache modes share this executable and have separate CTest timeouts. The live-input checks use explicit CRLF and LF bytes to verify complete lines, pending partial input, truncation and quitting on every platform. No game data is required.

- **GPU decode diagnostics** in the checked renderer/UI variant compare original draws with independently specified CPU vertices, including animated raw skinning. Intermediate replay writes its diagnostic output to a reserved region so blended bones cannot overwrite the original draw's result. The fixture allows several 60 Hz presents per animated bone update, retaining strict mismatch detection and framebuffer assertions.

- **Performance overlays** (`mhp3rd_perf_overlay_tests`) checks mode flags, compact text/padding and buffer boundaries, shared integer scaling and logging with synthetic statistics. `mhp3rd_settings_tests` checks settings serialization for all six modes; `mhp3rd_perf_compact_env_tests` and `mhp3rd_perf_compact_log_env_tests` check environment selection. No GPU or game data is needed. With renderer tests enabled, `mhp3rd_perf_renderer_tests` checks full/compact window and framebuffer captures, their corner placement, actual Vsync state and F3 hiding/restoring using public buffers. Its `--perf-overlay` mode retains synthetic BMP captures in the temporary fixture directory printed at the end for visual review; the default renderer/UI suite runs the same capture contracts and removes its fixture.

- **Kernel and HLE contracts** (`mhp3rd_kernel_hle_tests`) link the actual headless host through `mhp3rd_test_host`. Synthetic guest memory, a tiny public ISO, an independently written square font and temporary save files exercise allocation/coalescing, scheduling, synchronization/deadlines, interrupts/timers, I/O, system calls, utility dialogs, savedata and font dispatch. Real loopback TCP peers check PDP/PTP waits, cancellation, malformed relay records and host/join/stop behavior. User-data paths stay in the temporary fixture; CTest enables bounded OSK diagnostics and applies a 60-second timeout. These checks need no game data, generated game corpus, overlays, graphics or audio device.

- **PNG sizes and allocation failures** (`mhp3rd_png_size_tests`) checks rejection before allocation of invalid dimensions, overflowing filtered images and buffer capacities, padded and negative strides, every PNG filter, grayscale/RGB/RGBA round trips, and cleanup when each writer allocation fails. Tests use small synthetic pixels and a one-MiB allocator limit, with no game data.
- **ImGui texture security and debug formatting** (`mhp3rd_imgui_security_tests`) exercises texture size validation, invalid rectangle/padding rejection, failure before publishing texture state, Alpha8/RGBA pitch and pixel addressing, row-copy guards and default atlas building. Bounded allocator hooks and child processes cover oversized requests and allocation failure in Debug and Release without allocating large buffers. The formatter checks texture IDs above `UINT32_MAX`, ordinary IDs and a truncated output buffer.
- **Image conversion** (`mhp3rd_image_conversion_tests`) checks oversized 16-bit PNG conversion requests before allocation, freeing rejected input, and exact grayscale-to-RGBA output. Its allocator hook keeps synthetic oversized tests below one MiB.
- **Quest HUD layout** (`mhp3rd_hud_layout_tests` and `mhp3rd_settings_tests`) checks per-block scaling, corner anchors, Fill fitting, drag bounds, oversized blocks, clipping, invalid values, settings persistence and packet/deferred glyph ownership. Renderer/UI tests exercise the editor's rows, drag threshold, independent block edits, resets and hidden-HUD entry guard. Public SDL virtual gamepads verify focus transfer, D-pad/left-stick movement, both confirm conventions and cancellation. Keyboard tests cover arrows/WASD, duplicate direction inputs, pointer/touch exclusion during Move Block and faded/non-interactive panels; geometry tests check frame-rate-independent movement, diagonal speed and boundaries. Device checks still need the real game: enter a quest, resize and move each block while paused, resume, change area, use item selection, open game menus, test ranged gauges/ammunition and verify all defaults. Repeat with alternate aspect ratios/resolutions, touch input and multiplayer on the target platform. Synthetic geometry and UI checks do not certify every weapon-specific HUD element.
- **Game audio settings** (`mhp3rd_audio_settings_tests`) checks the original eight BGM/SFX levels on synthetic guest memory, independent channels, current music gain, invalid levels/pointers and executable guards. Renderer/UI tests exercise the real Audio menu, Master Volume, native level edits and defaults. For gameplay verification, change each level in both menus, listen after resuming, and save/restart/load to check persistence; these device scenarios are not proved by synthetic memory tests.
- **Guest PCM staging** (`mhp3rd_guest_pcm_tests`) checks stereo/mono decoding, signed sample extrema, exact-end mapped buffers and rejection of overflowing or unmapped requests before allocation. It needs no audio device or game data.
- **Archive-tool security regressions** run with `python3 profiles/mhp3rd/tests/tool_security_tests.py` and in the desktop CI jobs. Synthetic ISO records and overlay names exercise traversal rejection, existing symlink escapes, malformed directory records and cycles, and overlay command argument handling; they use no game data.
- **Framework tests** run with `ctest --test-dir out/framework` and need no game data.
- **Python lint CI** (`Python lint (Ruff)` in `.github/workflows/tooling.yml`) runs pinned Ruff correctness checks on all first-party Python scripts, tools and tests without game data or native builds. It fails on findings and excludes vendored/generated sources, game directories, overlays and build outputs. The same local command is documented in [CONTRIBUTING.md](../CONTRIBUTING.md#python-tooling); Python formatting is not enforced.
- **Unit-test CI** runs the framework and headless profile tests on standard GitHub-hosted Linux, macOS and Windows runners for pull requests, every pushed branch, and manual dispatch. The workflow in `.github/workflows/tests.yml` builds only `psprecomp_test_binaries` in Debug mode, then runs CTest with failure output and a per-test timeout. Failed jobs upload test logs and JUnit results when available. It uses no game data, generated game corpus, overlays or GPU. FFmpeg is disabled to avoid downloading and building application-only audio/video dependencies. The Vulkan descriptor-pool test is excluded from this renderer-disabled configuration. Android CI also cross-compiles the same targets with NDK 28.2 for `arm64-v8a` and `x86_64` at API 29 (Android 10). The x86_64 binaries run through ADB on a hardware-accelerated Android emulator, including the framework's synthetic code-generation checks. The runner deploys the shared C++ runtime, records each test's exit status and logs, applies a per-test timeout, and uploads diagnostics on failure. ARM64 is a compile check only. APK packaging, Java/JNI integration, Vulkan, gameplay and real Android devices still require separate testing, as does Steam Deck gameplay.
- **CodeQL security analysis** is defined by `.github/workflows/codeql.yml` using advanced setup for Actions, C/C++, Java/Kotlin and Python, with the extended query suite and local as well as default remote input sources on standard GitHub-hosted runners. C/C++ uses no-build extraction, so it needs no game data, generated corpus or overlay rebuild. Java uses a manual `javac --release 11` compilation of Yakumo's Android wrapper with Android API 35 and the release-pinned SDL3 dependency. SDL Java classes are prepared before CodeQL initialization; the traced app compilation resolves them through its classpath. No native code, emulator, APK, game data or overlays are needed for Java analysis. Review results under *Security and quality → Code scanning*; a successful scan does not replace builds or gameplay tests. GitHub Code Quality is a separate product and remains disabled.
- **Full application builds on every platform** — further work tracked in [#15](https://github.com/TeamGDB/Yakumo/issues/15). Unit-test CI does not build playable releases; release packaging remains a separate process.
- **Regression tests on your own copy of the game**, replaying recorded input and comparing frames against reference images — planned in [#16](https://github.com/TeamGDB/Yakumo/issues/16).

The completed local automatic device delivery selects `--profile quick`: bounded
real-game smoke and executed synthetic/native contract rows for ten categories,
with evidence kinds in the report. Windows/Deck lifecycle and ADB native-contract
gaps remain NOT TESTED. Google testing is deferred within #310/PR #311 and does
not block this local delivery. `--profile extended` retains the deeper
follow-up matrix and its failures/gaps. Neither a QUICK pass nor native transport
contracts certify full multiplayer hunts, imports, lifecycle or a release.

Unit tests do not replace gameplay checks. Use the smoke test below for changes that affect the game.

To reproduce the headless CI configuration from a clean checkout without game data:

```sh
cmake -S . -B out/ci -DCMAKE_BUILD_TYPE=Debug -DPSPRECOMP_PROFILE=mhp3rd -DPSPRECOMP_BUILD_TESTS=ON -DMHP3RD_RENDERER=OFF -DMHP3RD_FFMPEG=OFF -DPSPRECOMP_MSVC_MP_JOBS=1
cmake --build out/ci --config Debug --target psprecomp_test_binaries -j2
ctest --test-dir out/ci -C Debug --output-on-failure --no-tests=error --timeout 120
```

On Windows, run configuration, builds and CTest from the same x64 Visual Studio
Developer PowerShell or Native Tools command prompt. The runtime contract starts
a nested CMake compilation of a public synthetic fixture, so it needs the MSVC
SDK environment (`INCLUDE`, `LIB` and the tool paths) during testing too. Starting
CTest from an ordinary shell after building in a separate child shell does not
inherit that environment. The coverage-policy path-escape test uses a real
directory junction on Windows and a directory symlink on POSIX; Windows does not
need administrator privileges or Developer Mode for this test.

For suspected vulnerabilities, follow [SECURITY.md](../SECURITY.md) and report privately. Dependabot alerts and security updates cover supported dependency manifests; libraries downloaded by CMake or vendored in the profile still need separate version and advisory checks. Secret scanning and push protection are enabled for this public repository.

### Native C++ coverage

`make coverage` uses a separate instrumented Debug build in `out/coverage`,
compiles public native tests, the application with an empty generated-code
registry and the command-line tools, runs the full registered suite and merges
fresh Clang profiles. It never compiles local game-derived generated units or
rebuilds overlays. Normal builds keep `PSPRECOMP_COVERAGE=OFF`; coverage and
sanitizers use separate build directories.

The project coverage workflow runs on every branch and PR. It enables the
Vulkan renderer and system FFmpeg, builds the pinned SDL dependency, and
collects native, Python and Android Java reports. It runs the complete suites
before requiring **80% coverage of changed executable lines**; the overall
percentage has no minimum. The `project-coverage` artifact includes per-language
HTML reports, native LCOV, the JSON/Markdown source inventory and diagnostics.
See [COVERAGE.md](COVERAGE.md) for commands, comparison bases and remaining gaps.

A header containing declarations or member defaults can have no standalone
LLVM line mapping even when its implementation is exercised. The small reviewed
manifest `scripts/ci/coverage_unmapped_headers.json` records an exact SHA-256
fingerprint and rationale for each such header. These stay visible as unmeasured
in the inventory, without an invented percentage, and are listed separately in
the diff report. Any header edit invalidates its exception until reviewed again;
an emitted mapping always uses the normal 80% gate. Unknown implementation files
still fail the gate. Regression tests check both source mutation and mapped-line
failures.


On Linux use Clang/LLVM 18 and compiler-rt; on macOS use Xcode Clang and its
matching `xcrun llvm-cov`/`llvm-profdata`. `COVERAGE_CXX` selects the compiler,
but report tools must match its profile format. Native coverage currently
supports neither Windows nor cross-compilation. Headless native tests still
run on all supported desktop runners and on the Android x86_64 emulator.

The native denominator includes tracked first-party production C/C++ under
`include/psprecomp/`, `src/`, `tools/` and `profiles/mhp3rd/host/` that have a
coverage mapping in the application, tools or test binaries. Vendor sources,
test code, generated/game code and Python are excluded. Unmapped sources stay
visible with unknown executable-line counts; absent platform paths and child
processes that abort without flushing profiles remain gaps. Compiling renderer
and audio mappings does not establish GPU/audio behavior coverage. The report
does not claim the entire project has been tested.

The runner clears previous native reports/profiles before testing. Missing
instrumentation, test failures and collection failures fail the job. LLVM can
report unused zero-hash inline stubs when another translation unit emits the
function; only stubs whose emitted mapping exists are accepted, with retained
diagnostics. Nonzero mismatches and missing emitted mappings fail reporting.
Collection uses one LLVM export/rendering worker: LLVM 18's parallel debug
export has aborted with an invalid free in CI. The serial mode retains the
same binaries and mappings and still fails on unreviewed diagnostics.
See [Clang's coverage guide](https://clang.llvm.org/docs/SourceBasedCodeCoverage.html)
for the source-based metrics.

### Native ASan and UBSan

The separate `.github/workflows/sanitizers.yml` job uses Ubuntu 24.04 and the versioned Clang 18 toolchain packages (including compiler-rt and llvm-symbolizer). Distribution security updates remain available; the job prints the effective compiler version. Normal builds keep `PSPRECOMP_SANITIZERS=OFF`. The opt-in configuration instruments compilation and linking of the framework, profile test sources and dependency implementations with `-fsanitize=address,undefined`, debug information, frame pointers and `-O1`. UBSan recovery is disabled; ASan/UBSan reports and detected leaks fail the check. Sanitizer failures use direct nonzero exits instead of SIGABRT, so the existing negative tests cannot mistake a report for an expected assertion abort. No suppressions or test exclusions are configured.

Reproduce it on native Linux with Clang 18 installed:

```sh
cmake -S . -B out/sanitizers -G Ninja -DCMAKE_CXX_COMPILER=clang++-18 -DCMAKE_BUILD_TYPE=Debug -DPSPRECOMP_SANITIZERS=ON -DPSPRECOMP_PROFILE=mhp3rd -DPSPRECOMP_BUILD_TESTS=ON -DMHP3RD_RENDERER=OFF -DMHP3RD_FFMPEG=OFF
export ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=0:exitcode=99
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1:abort_on_error=0:exitcode=98
export ASAN_SYMBOLIZER_PATH=/usr/bin/llvm-symbolizer-18
python3 scripts/ci/check_sanitizers.py out/sanitizers
cmake --build out/sanitizers --target psprecomp_test_binaries -j2
ctest --test-dir out/sanitizers --output-on-failure --no-tests=error --timeout 120
```

The instrumentation check creates and removes a temporary CMake project using the same sanitizer module and configured compiler. Heap use-after-free, signed overflow and a leaked allocation must each produce their specific sanitizer diagnostic and a failing exit status. The complete headless native suite includes parser, allocation, PNG, both font libraries and ImGui boundary regressions using public synthetic inputs. Failures retain CTest, configure and probe logs as CI artifacts for seven days.

ASan typically adds about 2x execution time according to [the Clang documentation](https://releases.llvm.org/18.1.8/tools/clang/docs/AddressSanitizer.html); memory and build overhead vary by test. This configuration targets native Linux Clang 18 or newer only. Windows, macOS, Android, Vulkan, audio/FFmpeg, generated guest code, overlay libraries and full gameplay are not validated by this job. Sanitizers observe executed paths and do not prove unexecuted code safe; see [UBSan's documented checks and recovery policy](https://releases.llvm.org/18.1.8/tools/clang/docs/UndefinedBehaviorSanitizer.html).

### Switching CodeQL from default to advanced setup

GitHub default setup blocks result uploads from advanced workflows. When deploying the committed CodeQL workflow, disable default setup under the repository's security settings, then dispatch the `CodeQL` workflow on `main`. Confirm that all four language analyses complete and Java resolves the Android/SDL calls before retiring the previous default configuration. Keep default setup active while reviewing this migration; local Java compilation alone does not verify CodeQL database quality or SARIF uploads. The language categories remain `/language:actions`, `/language:c-cpp`, `/language:java-kotlin` and `/language:python`; existing alert history must be checked after the first advanced scan.

To reproduce only the Java compilation with a local Android SDK and the release-pinned SDL source:

```sh
python3 scripts/ci/android_java.py "$ANDROID_HOME/platforms/android-35/android.jar" /path/to/SDL3-source out/java-check --stage sdl
python3 scripts/ci/android_java.py "$ANDROID_HOME/platforms/android-35/android.jar" /path/to/SDL3-source out/java-check --stage app
```

These checks compile SDL first, then Yakumo. In the CodeQL workflow initialization runs between those stages so the app is analyzed with its actual dependencies. Android API 35 is the compilation API, not a change to the application's Android 10 minimum requirement.

### Font bitmap allocation guards

`mhp3rd_font_bitmap_tests` and `mhp3rd_imgui_font_bitmap_tests` exercise both vendored stb_truetype copies with the same independently authored synthetic square font. They check oversized and invalid bitmap/atlas dimensions, row strides, non-finite scales, SDF padding and allocation failures, oversized or failed rasterizer scratch allocations, a glyph too wide for the baking atlas, and unchanged small bitmap/SDF output. The allocator and clear hooks bound synthetic requests; no external font, game data or GPU is required. These checks do not establish that stb_truetype can safely parse arbitrary untrusted fonts.

## Smoke test

About fifteen minutes. It walks through every part of the game that currently works, so a regression anywhere shows up. Start from a fresh profile — rename `profiles/mhp3rd/game/ms0` aside — so earlier state cannot hide a problem.

Before you start, write down the commit you are testing: `git rev-parse --short HEAD`. A result is only useful with it.

A released build is tested the same way. Note its version and which download it is (Flatpak or tarball) instead of the commit, start it through its launcher (`flatpak run io.github.teamgdb.Yakumo` or `./yakumo`, from a terminal to see the console), and start from a fresh data directory: for the Flatpak, move `~/.var/app/io.github.teamgdb.Yakumo` aside; for the tarball, `~/.local/share/Yakumo`. The first start then runs the setup from your disc image, which is part of the test. [`LINUX.md`](LINUX.md) says where a release keeps its saves.

| # | Step | Expected |
| --- | --- | --- |
| 1 | Start `out/mhp3rd/bin/Yakumo` | A window opens; the console lists 355 overlay corpora, the renderer and the audio device |
| 2 | Wait through the logos | Movies are skipped (see #6) and the title screen appears; streamed music is silent (see #5) |
| 3 | Start a new game | Character creation appears |
| 4 | In character creation, change each option | The character model is whole and textured, animates, and changes with each option |
| 5 | Enter a name, confirm, and save to a slot when asked | The console logs `[savedata] saved … ULJM05800 (encrypted)` and the game moves on to the hot spring scene |
| 6 | Watch the hot spring scene | Water, steam and the waterfall draw correctly; characters have soft shadows, not white patches |
| 7 | Talk through the scene and walk out | The village loads; the marker over an NPC's head is red, characters are shaded, and distant geometry fades into the fog |
| 8 | Walk around the village | Everything draws; it runs slower than elsewhere (see #7) |
| 9 | Take a quest and depart | The quest map loads with the HUD, the minimap and the character's weapon |
| 10 | Hunt a small monster | Monsters appear and animate; attacks, hits and sound effects work |
| 11 | Stand still with no input for ten seconds | The character and the camera stay still |
| 12 | Move the camera with the right stick, if you have a gamepad, and with the mouse | The camera turns and stops when the stick is released or the mouse stops |
| 13 | Return to the village | The village loads again |
| 14 | Close the window and start the game again | The console logs `[savedata] loaded … (decrypted)`; after the title screen, character select lists the character from step 5 |
| 15 | Pick that character | The game continues from the save |

### What to watch for throughout

- Any line reading `[interpreter] no recompiled function at …` — that code runs about twenty times slower. Note the address.
- Missing, torn or flickering geometry, and black or white patches where effects should be.
- The console's last lines if the game stops or crashes.

### Analog camera regression (#106)

Build `mhp3rd_camera_tests` and run it through CTest. These checks require no game data and cover dispatch interception, proportional rates, fractional yaw, pitch limits, release without filter catch-up, Off passthrough, special modes, scene changes and the extent of guest writes.

For the manual check, start without `MHP3RD_TRACE_CAMERA` or `MHP3RD_FIND_CAMERA`. Keep **Controls → Analog camera** on (the default), then enter an ordinary quest. Test small and full stick deflections on both axes, release, reversal, movement near walls, a zone transition, L recentre, physical D-pad commands, and Off/On toggles. With a bow and a bowgun, aim (R, and the bowgun scope) and move the right stick, then the mouse: the aim must move in proportion on both axes without shaking when the motion starts, stops or reverses, stop at its vertical limits, and the camera follow it; the analog camera must take over again after the aim. Climb a wall (in the Tundra, the ice wall by the frozen waterfall) while pushing the right stick up and down: the camera still turns sideways on the wall, and back on the ground it is as far from the hunter as before the climb (#225). Confirm that the village cameras retain their own behaviour. Watch for residual vertical coast and camera movement after input has stopped. Repeat on Steam Deck before marking that platform verified.

### Picture shape and size (#117)

Build `mhp3rd_aspect_tests` and run it through CTest. These checks need no game data and cover what is written to guest memory for a wider or narrower view, that the game's own shape writes nothing, that switching back restores every value bit for bit, and that different game code is left alone.

For the manual check, open **Video** in the menu and compare the three **Aspect ratio** values on the same screen, in a quest and in the village:

- **Original** with a fixed resolution looks exactly as before, bars included.
- **Fill** fills the window with no bars. Circles (the minimap, round icons) stay round; the 3D view is not stretched: a monster turning in place keeps its proportions. The HUD sits in a centred PSP-shaped area.
- In **Fill**, look for objects popping in or out at the left and right edges while the camera turns, especially at 21:9 or wider.
- Fades, the pause menu's darkening, the blur of the item and map menus, and the quest-reward screen cover the whole window.
- Switching the value back and forth takes effect at once; the console logs `[aspect] the game's view is … wide to 1 high`, and back at Original the game's `1.76471`.
- With **Resolution** on Auto, resize the window, toggle fullscreen and, where possible, move it to another display: after a moment the console logs `[render] internal resolution W×H` with the window's size.
- On a Steam Deck (1280×800, 16:10), Fill with Auto draws 1280×800 and should hold 30 fps in a quest.
- On a phone with a notch or a camera hole (#170), in both landscapes, after turning the phone, after returning from the home screen and after pulling down the notification shade: Fill covers the whole screen, the cutout's edge included, with no black strip beside the cutout; Original shows bars of the same width on both sides; Stretch is letterboxed evenly by the cutout's depth. The touch controls stay clear of the cutout. The log's `[render] layout` lines give the window, the surface, the cutout and the picture's place for a report.

### Keyboard and mouse (#94)

`mhp3rd_input_tests` (CTest) checks the bindings and control presets without SDL or game data: key and pad button names, how `settings.ini` spells them and their combinations, the shipped presets, turning earlier versions' bindings and trigger profiles into a preset, the menu's rebinding rules, conflicts and what held inputs press. `mhp3rd_settings_tests` reads and writes presets through `settings.ini`'s keys. `mhp3rd_camera_tests` covers the mouse in the camera layer: its turn in the ordinary camera, sizing the game's aim steps from the mouse (including a step the game makes an update late, and one made after the mouse stopped), and switching the game's own turn where the port does not drive the camera.

For the manual check, unplug the gamepad (or leave it untouched) and play from the title screen with the keyboard and mouse only, on the default layout (see the profile README's *Keyboard and mouse*):

- While the game window has focus the pointer is hidden and captured. Esc opens the menu and the pointer comes back; closing the menu takes it again. Switching to another window (Cmd+Tab, Alt+Tab) gives it back; returning takes it again. The on-screen keyboard for the hunter's name and the setup screens never take it.
- Create or load a hunter, walk the village with W A S D, talk (F or the right button), take a quest from the menus (F or the right button confirms, Space goes back) and depart.
- In the quest, the mouse turns and tilts the camera smoothly and stops where it stops; *Mouse sensitivity* and both *Invert mouse* settings change it at once. With *Analog camera* off, moving the mouse sideways turns the game's own camera while it moves. Q puts the camera behind the hunter.
- Attack with the left button, roll with Space, use an item with E, guard or run with Left Shift. With a bow: hold Left Shift and move the mouse, the aim follows in proportion, then shoot with the left button; with a bowgun, fire with the right button. Rolling or walking while aiming must not move the aim more than the game allows.
- Hold a key or a mouse button, open the menu with Esc, release it, close the menu: nothing stays pressed. Pick the gamepad up mid-quest and put it down again: both work, and no camera motion is left over.
- In Controls, rebind a control (activate its row, press a key or a mouse button), check it in play and in `settings.ini`: the change becomes a preset of your own named *Custom*. Bind a combination (hold Left Shift, press F) to *△ + ○ (together)* and check the combined attack in a quest. Bind a key another control has and see both rows turn red. Switch *Preset* to Classic keyboard and back, rename and delete your preset, and try *Restore control defaults*.
- With a gamepad, rebind a button under *Gamepad buttons* and a combination such as LB + ○; try the Modern preset (RT attacks, LT guards) and Left-handed (the right stick moves).

With `MHP3RD_TRACE_PAD=1` the console shows `[pad] pointer captured` and `[pad] pointer free` as the pointer changes hands, and the mouse's motion in counts and degrees.

### Touch controls (#174)

`mhp3rd_touch_tests` (CTest) checks both touch layouts without a screen: that the Action layout fits 20:9, 16:9 and tablet shapes with no two elements overlapping, how `settings.ini` spells a placement, that a button presses its PSP buttons (the combined attack △ and ○ in one frame), that the stick, a button and a camera drag work at once, that a thumb slides across the attack cluster, that a quick swipe presses D-pad Left or Right for a moment and a slow drag in the swipe area turns the camera instead, and that hidden and rebound elements behave. On a desktop the input script's `finger`, `hold` and `swipe` steps are a virtual touch screen, and `drag` moves the menu's pointer as a touch does (see `host/ui/input_script.hpp`).

On a phone, with Controls → Touch screen → *Layout* set to Action, in a quest:

- Move with the stick while attacking and turning the camera with another finger; hold R (Guard) and attack; tap the combined attack button and see the combined attack come out at once.
- Evade, sheathe with □, open the item pouch with L and scroll the item bar with quick swipes left and right in the area above the middle; a slow drag there turns the camera.
- Pause opens Yakumo's menu; Start and Select open the game's.
- *Edit the action layout…*: move, resize, rebind (for example Special to R + △) and hide elements, change the opacity and haptic feedback, leave and come back, restart the app: the layout is as you left it. *Reset the whole layout* brings the first one back.
- In both layouts, R3 starts in the bottom-right corner; the Action button shows a crosshair. Check its gamepad assignment, default lock-on on release, drag-away cancellation and hiding in the editor. On an Android device, enable/disable Haptic Feedback for each layout and check button presses and PSP D-pad direction changes; holding still, moving the stick or dragging the camera should not repeat vibration.
- The ordinary Controls menu has no D-Pad switch. Hide/show the PSP D-pad with its screen button and its editor's Shown option, then save/restart: the visibility agrees in both places and no old direction remains pressed. Restore Control Defaults and Reset the whole layout restore the default visible D-pad. Optional builds can retain the old menu row with the `MHP3RD_SHOW_TOUCH_DPAD_SETTING` compile definition; its underlying setting and runtime functionality remain available in normal builds.
- Rotate the phone and come back from the background: the layout stays clear of the cutout and the game's health, sharpness and item bar.
- Set *Layout* back to PSP buttons: the old layout is unchanged.

### Android display refresh (#295)

Before the next release, test the packaged APK on an Android 15+ device with
an available 90/120 Hz mode. Record the OS display mode separately from
Yakumo's presented FPS, guest FPS and game speed: a cached SDL refresh value
alone does not establish the physical mode.

- Select 30, 60, 90, 120 and Match display where supported. Check the active
  display mode and observed frame pacing in the same village and hunt scenes,
  with the same resolution and Vsync setting. The game must retain normal
  timing; higher presented FPS must not accelerate the 30 FPS simulation.
- Change rates while running, restart, rotate and return from the background.
  Verify the selected setting persists and the surface request is reapplied.
- Compare Original and runtime-translated text at identical settings, including
  quest-list/detail loads. Record thermal conditions and sustained performance.
- Check Android 10 startup/fallback separately: the unavailable API must not
  prevent loading. Android/vendor battery and thermal policy may choose a
  lower mode; report that behavior rather than requiring a global override.
- Use `MHP3RD_NO_DISPLAY_RATE_REQUEST=1` in an isolated developer package for
  a bounded comparison. Restore test settings and stop owned test processes.

Synthetic loader and frame-rate policy tests do not replace these physical
checks. List unavailable modes/devices and skipped scenarios explicitly.

### Texture pack import (#49)

`mhp3rd_texture_pack_tests` (CTest) checks the import without game data or a window: finding a pack in each layout (the pack folder, `textures/NPJB40001`, `NPJB40001`, `PSP/TEXTURES/NPJB40001`, in any case), compatible `ULJM05800` packs and exact-release override priority, legacy `quick` keys accepted and hashless packs refused, zipped packs refused with "unpack it first", key, image, size and missing-image counts, the copy into a staging folder, the swap that moves the old pack to `textures/.backup/<date>_<time>/NPJB40001`, cancelling, and where the pack is read from with `MHP3RD_TEXTURE_PACK` and a pack used in place. `mhp3rd_texture_pack_tests --check <folder>` prints what the menu would find in a real folder and reads nothing else.

`mhp3rd_texture_menu_tests` runs the renderer with a disposable pack. It checks Back on other tabs while the browser or removal confirmation is idle, Back within each screen, and the menu and tab locks during removal.

For the manual check, use a throwaway data folder (`MHP3RD_DATA_DIR`, with a copy of `settings.ini`, `EBOOT.ELF` and the disc image) and a real pack, then in **Video**:

- *Import texture pack…* with the gamepad only: browse to the pack, open its folder (it is chosen at once), and read the review: the key count, hash, images, size, missing images, free space and the pack in use now. Back returns to the folders; *Cancel* imports nothing.
- Choose the pack's parent folder and a folder holding `PSP/TEXTURES/NPJB40001`. Both should find the pack. A compatible `ULJM05800` pack should also be accepted with or without `NPJB40001 = true` under `[games]`. A pack listing only an unrelated game should be refused.
- Check that the review accepts a legacy pack with `hash = quick` in `textures.ini` and explains why a copy with no hash is refused.
- Leave the import browser idle, switch to **Audio** and press Back. The menu should close. Repeat from **System → Remove Installed Texture Pack…** with an installed copy, leaving the confirmation unanswered. Reopen the menu and return to System. Back on the confirmation should keep the pack and return to System. During a copy or removal, tab changes and menu close requests should stay blocked.
- *Copy into Yakumo's data folder*: the progress bar moves, the game keeps drawing (or stays paused) without stutter, Esc/Start do not close the menu. Cancel half way: the console logs `[texpack] copy cancelled`, the result says nothing changed, `textures/` holds no `.incomplete-…` folder and the old pack still draws.
- Copy again to the end: the Texture pack row shows the new count within a frame or two and the textures change on screen. Import a second time: the first pack is in `textures/.backup/<date>_<time>/NPJB40001`, whole.
- *Use it where it is*: nothing is copied, `settings.ini` has `video.texture_pack_folder`, the textures stay. Rename the pack folder and turn *Texture pack* off and on: the row says *Pack folder missing: …*. *Stop using the pack folder* goes back to the installed pack.
- With the keyboard and mouse: the same with clicks, and drag the pack folder from the file manager onto the window while the browser is open.

#### Android folder access (#160)

Before the next release, check texture-pack and mod imports from a folder
inside Downloads and from an SD card with Android's system picker, without
root or broad storage permissions. Use unpacked synthetic fixtures first.
Check cancellation, denied access, restarting with imported content and
replacement backups. Existing saves, translations and log exports must remain
available through their respective menu actions. Physical Android 16 testing
is required before marking the reported device restriction verified.

### Mods (#79, #80, #82)

`mhp3rd_mods_tests` (CTest) needs no game data: `mod.ini` reading (quoted values, lists, a quote left open, `Version` and the PSP default, `FilesHD`/`TargetHD`, packs, pseudo packs, equipment slots, code mods refused, missing files and bad targets), mhp3reload's files named by id, priority and conflicts, packs and dependencies, the saved choices, import and its backup, the `DATA.BIN` obfuscation from any byte, and a small archive served with a grown replacement, a smaller one, a patch and a moved verbatim entry, read whole and in pieces. `mhp3rd_mods_tests --check-disc <image.iso>` reads the real directory (only that) and checks that it encodes back to the disc's bytes.

For the manual check, never use downloaded mods for a regression you cannot undo: use a throwaway data folder (`MHP3RD_DATA_DIR`, with copies of `settings.ini`, the saves, `EBOOT.ELF` and the disc image) and `MHP3RD_MODS_DIR` pointing at a scratch folder, and make test mods from the game's own files with `profiles/mhp3rd/tools/databin.py … extract`: for example file `0FEE` (the game menu's textures) with part of each texture's pixels overwritten, in a folder with a `mod.ini` of `Type="File"`, `Version="HD"`, `Files`, `Target="0FEE"`. Run with `MHP3RD_TRACE_MODS=1`.

- With no mods folder, the log has no `[mods]` lines beyond the count, and the game is unchanged.
- Turn the mod on in **Mods** and restart: the log lists `0FEE <- …` and `[mods] read 0FEE …` lines, and the game menu (after the title) shows the change. Turn it off: *Applied* and, after a restart, the original textures. `MHP3RD_NO_MODS=1` gives the original too, with the mod still on in the menu.
- A copy of the same file 300 KiB larger (zeros appended): *Restart to apply* and *Restart Now*; after the restart the log says `DATA.BIN grows from 1208858624 to …` and the title screen, its music and the intro movie, all read from entries after the grown one, are as before.
- A patch mod (`Type="Patch"`) for `0FEF` with blocks of `(offset, length, bytes)` into its textures and `FFFFFFFF00000000` at the end: stripes on the title screen. Together with the grown `0FEE`, which moves `0FEF`, the same.
- Two mods on the same file: *Conflicts* names the winner; *Priority* left and right changes it (after the next load or a restart).
- A `mod.ini` without `Version`, a `Type="Code"` mod and one with a missing file show as *Cannot be used* with the reason.
- *Import Mod…* with the gamepad only, then with the mouse and by dropping a folder on the window: a single mod folder, a folder holding two, and a mod already installed (it moves to `mods/.backup/<name>-<time>`). The imported mods are off. A preview.png shows on the mod's screen.
- An equipment mod: type the target file id on the on-screen keyboard; the row shows it and `mods.ini` has `slot1=`.

### Folder names outside ASCII (#129)

`mhp3rd_path_tests` (CTest) needs no game data. It works in a temporary folder named `Юникод_テスト` and checks the UTF-8 conversions and environment variables, `settings.ini` with UTF-8 paths in it, writing a save there (and that no `.tmp` file is left), exporting and importing it, finding, checking, copying and installing a texture pack whose image has a Cyrillic name, opening a font copied there (skipped when the system has none of the fonts it looks for), opening a disc image and an executable there, the data folder named by `MHP3RD_DATA_DIR`, a portable `data` folder beside a `portable.txt`, and writing a screenshot into the data folder.

The manual check matters most on Windows, where the standard library's narrow paths use the ANSI code page. Use a user folder, or a data folder, whose name that code page cannot hold: Cyrillic on a Western system, Japanese on a Russian one.

- Either sign in as a user with such a name (for example `Юзер`), or set `MHP3RD_DATA_DIR` to a folder like `C:\Игры\ヤクモ データ` in the terminal you start Yakumo from (`$env:MHP3RD_DATA_DIR = 'C:\Игры\ヤクモ データ'` in PowerShell).
- Put the disc image in a folder like `C:\Образы\モンハン` and run the setup (`Yakumo --install`, or delete `settings.ini` to get the screens): the file browser shows the folder names correctly, the checks pass, and both *Copy* and *Use in place* finish. `settings.ini` in the data folder, opened in Notepad as UTF-8, shows `disc_image=` with the full name.
- Also from the terminal: `Yakumo --install "C:\Образы\モンハン\MHP3rd HD.iso" --in-place`, then `Yakumo` alone starts the game.
- Save in game, quit, start again: the save loads. The console's `[savedata] saved … bytes to …` line names the folder (as `?` where the console font has no glyph, which is fine) and the game does not stop there.
- In the menu's *Saves*: *Export Save…* to a folder with such a name, *Import Save…* back from it (the check passes, *Restart now* restarts Yakumo and the save loads), *Back Up Saves…* to such a folder; *Open the Data Folder* and *Open the Backups Folder* open Explorer in the right place.
- *Import texture pack…* from a folder with such a name, both copied and *Use it where it is*; restart and check the pack still loads.
- Put a `.ttf` with a Cyrillic file name into the data folder's `fonts` folder (*Open the fonts folder* under **Video → Font**) and pick it under *Font*: it is listed and used, and still used after a restart.
- *Set Up Game Data Again…* in the menu restarts Yakumo into the setup.
- *Save network log* under **Network** writes a file into `logs` in the data folder.
- `MHP3RD_SCREENSHOT_DIR` set to a folder with such a name gets the screenshots.
- F12 in the game writes a screenshot into `screenshots` in the data folder, and *Open the Screenshots Folder* opens it.
- A portable copy: Yakumo unpacked into a folder with such a name, with `portable.txt` beside `Yakumo.exe`, keeps settings and saves in its `data` folder.
- **Controls → Controllers**: set up a controller; `gamecontrollerdb.txt` is written into the data folder and read again at the next start (the log's `[pad] … mapping(s) … from` line).

### Renderer performance paths (#92)

For large-monster CPU cost, `mhp3rd_ge_state_tests` verifies sparse indexed
skinning against full-span decoding, including all weight/normal/position and
index formats, repeated/nonmonotonic indices, the maximum 16-bit index,
mirrored EDRAM, morph/through fallbacks and raw GPU comparison. Fractional
eight-bone fixtures require bit-identical referenced attributes. The legacy
variant sets `MHP3RD_NO_SPARSE_VERTEX_DECODE=1`; the scalar and checked variants
retain their existing independent checks. Temporal-replay fixtures require
the full current span, including vertices referenced only by an older frame.
The renderer/HLE policy disables compaction while frame interpolation records
skinning data, and re-enables it at the ordinary presentation rate.
No private data or timing threshold is needed for these regressions.

Use the [Barioth benchmark](DEVICE_TESTING.md#barioth-encounter-performance) for
actual combat measurements. `MHP3RD_NO_SPARSE_VERTEX_DECODE=1` restores the old
CPU path. For a separate continuous-scene diagnostic,
`MHP3RD_PERF_ALTERNATE=sparse` alternates it each second; the `[perf]` line's
`alt on/off` names the window it covers. Keep mixed-mode diagnostics separate
from fixed-artifact baseline/candidate timing reports. With
`MHP3RD_CHECK_DECODE=1`, any `[sparse-decode-check] referenced vertex differs`
is a failure. Require positive `[sparse-decode-check] N draws compared, 0 differed`
progress before claiming that the gather checker ran. Comparisons are too
expensive for performance measurements. Interpolated 45/60/90/120 FPS rendering
retains its full spans and receives no sparse-decoding performance claim.

Build `mhp3rd_render_tests` and run it through CTest: it checks, without a GPU or game data, that the index lists transformed draws are now drawn with name exactly the vertices the old expansion wrote, in the same order.

The speed changes each have an off switch that restores the old path: `MHP3RD_NO_DIRECT_VERTICES`, `MHP3RD_NO_LOOKUP_CACHE`, `MHP3RD_NO_BUFFER_REUSE` and `MHP3RD_NO_DRAW_MERGE`. When a frame looks wrong, run once with all four set: if the fault goes away, set them one at a time to find the change behind it, and report which. `MHP3RD_CHECK_DIRECT_VERTICES=1` compares every transformed draw with the old expansion while playing and prints `[direct-check] N draws compared, M differed`; M must stay 0.

To measure, run with `MHP3RD_PERF=log MHP3RD_TRACE_STALLS=1` and stand still in the village by the shop and the smithy passage for a minute. `MHP3RD_PERF_ALTERNATE=direct,lookup,reuse,merge` turns the new paths off every other second; compare the `render` and `gpu` numbers of the `alt on` and `alt off` lines. A spike shows up as a `[slow-frame]` line naming where the frame waited.

### Frame rate (#39)

With `MHP3RD_RENDERER_TESTS=ON`, run `mhp3rd_hud_preview_tests` through CTest.
It redraws a synthetic held frame 100 times at each of the 30, 60 and 120 FPS
settings. It checks the edited pixels, zero pending replay draws and groups,
the retained gameplay pair, two resumed flips, menu input capture and a nested
photo mode preview. A synthetic GE clear also goes through the display HLE
and paused ImGui menu, with three layout changes and one redraw per change.
The driver may cap the effective rate. For a gameplay
check, drag a HUD block while paused in a quest, resume and watch for stale
geometry during the first movement. Repeat from photo mode and verify that
the camera remains paused until released.

Build `mhp3rd_interpolation_tests` and run it through CTest. It needs no GPU or game data and checks matching draws between two frames, the cut rules (a camera turn that keeps growing past 30 degrees blends, a sudden one does not), blending, when each present falls and what it shows at 45, 60, 90 and 120 (the blend factors, no picture going back, skipped presents never queued), and how the frame rate steps down and back up.

For the manual check, open **Video → Frame rate**:

- **30** looks and times exactly as before. The `[perf]` line has no `interpolation` field.
- At **60**, walk and turn in the village and in a quest: movement, the camera and characters' limbs are smooth, with no doubled or jumping objects. The interface and the minimap stay as they are. A camera cut in a cutscene, entering an area and a loading screen show no blended frame.
- In a quest with **Controls → Analog camera** on and *Camera speed* at 720, turn the camera at full deflection, alone and diagonally with the tilt: no stutter, and with `MHP3RD_TRACE_INTERPOLATION=1` the `[interp]` lines show no `camera turned` or `camera moved` cuts while turning (a turn measured 24.5-25.4 degrees and 174-180 units per game frame on the Mac).
- Switching the value while playing takes effect at once; the menu pausing the game and resuming it, changing *Resolution*, *Aspect ratio* or *Vsync*, and turning *Game speed* to Unlimited (which greys the row) do not break it. Switching to 120 on a 60 or 90 Hz screen with Vsync never stalls the game: the row shows *120 (running at 90)*.
- **Lower when behind**: with it off, the chosen rate stays even if `speed` drops; with it on (the default) a rate the machine cannot hold steps down within two seconds and the log says why. *Restore video defaults* sets it back to On.
- The pad: walking, attacking and turning respond as quickly at 30 as before, or quicker. With `MHP3RD_PAD_AT_FLIP=1` the old reading at the flip comes back, to compare.
- During a camera turn the `[interp] plain:` line must show only `at the newest frame` (30 a second), and no `camera moved` cuts; the hunter must not shake against the scenery.
- The braziers in front of the guild hall and in the gathering hall burn as fast as at 30. NPCs, villagers and single objects never appear displaced for one present while you walk or turn; the `[interp] guards:` line counts the pairs it gave up. For comparison, `MHP3RD_INTERPOLATION_NO_FLIPBOOK_GUARD=1` and `MHP3RD_INTERPOLATION_NO_MOTION_GUARD=1` bring the old behaviour back.
- At **30**, **60** and **120**, abruptly reverse movement to turn the hunter around, repeatedly in the village and in a quest. The model must remain visible with its volume intact. Compare the same equipment, location and input with `MHP3RD_INTERPOLATION_LEGACY_TURNS=1`; the original affine blend returns. The public interpolation suite checks exact half-turns about all three axes, large positive/negative turns, scale, handedness and degenerate fallbacks.
- Enter area 1 of Deserted Island from camp in village quest 505, *King of the Sky!*. At 90 FPS, stand still, turn the camera in both directions and walk uphill. Compare the same route with `MHP3RD_INTERPOLATION_LEGACY_CAMERA=1`. With `MHP3RD_TRACE_INTERPOLATION=frames`, check for sudden camera displacement and thousands of rejected pairs on stationary frames. Check the scenery separately from Rathalos movement in combat.
- Compare the first continuous shot of Amatsu's introduction (#197, #344) at 30 and 120 FPS. At 120, compare the default with `MHP3RD_INTERPOLATION_LEGACY_SKIN_MOTION=1` at the same camera angle. With `MHP3RD_TRACE_INTERPOLATION=1`, look for `[interp] fast skin:` when the actor travels more than 120 units relative to the camera. Check the actor, scenery and actual shot cuts separately. Leave the unrelated experimental `MHP3RD_INTERPOLATION_SKIN_MOTION_GUARD` unset: its centroid holds can hide fast movement.
- Check Uragaan rolls and Barioth landing pounces at 120 FPS (#304). With `MHP3RD_TRACE_INTERPOLATION=frames`, look for `fast skin pairs kept above 180 units` during the move. This counts unambiguous shared-root pairs in (180, 200] on frames without a cut. Check the motion visually for trails or jumps and verify that the hot spring's glints still stay in place. The regression tests cover a moving camera, a fast shared root, a separated part, duplicate instances, a teleport and the legacy switch.
- `MHP3RD_CHECK_REPLAY=1` must print `0 of N pixels differ` for every check.

To measure, run with `MHP3RD_PERF=log MHP3RD_TRACE_INTERPOLATION=1` and stand still in the village by the shop and the smithy passage. `MHP3RD_FRAME_RATE_CYCLE=30,45,60,90` switches the rate every ten seconds; skip the first two `[perf]` lines after each `[interp] cycle:` line. For each rate read:

- `[perf]`: `fps` (45, 60 or 90 — on a Steam Deck with Vsync, 120 and *Match display* run at 90), `speed` (100%), `render` and `gpu` per game frame, and `frame … max` (no regular spikes above the present interval).
- `[interp]`: `presents` and `skipped` (0 or close to it), the ms of a blended present and of its `recording`, its `gpu`, `late up to` and the `delay` (at 90 on a Steam Deck about 26 ms, with the game's `code` about 4 ms). On the `plain:` line only `at the newest frame` should count, and `display busy` and `over budget` should stay at 0.
- No `[interp] frame rate … -> …` line while standing still; if one appears, it gives the speed, the spare time a frame and the cost of a blended present that made the rate step down.

`MHP3RD_INTERPOLATION_EXTRA_MS=16` with *Frame rate* 90 shows the step-down on a fast machine: within a few seconds `[interp] frame rate 90 -> 60: the game had no time to spare`, then 60 fps with nothing skipped.

### Save data (#167)

`mhp3rd_savedata_tests` (CTest) needs no game data: encryption and `PARAM.SFO` round trips, checking a save, import with the replaced save moved to `.backup`, export, backups with and without a timestamp (an earlier backup is replaced only when the player agrees), and the release a build's version belongs to, which decides when the backup reminder shows.

For the manual check use a throwaway data folder (`MHP3RD_DATA_DIR`, with a copy of `settings.ini` and `EBOOT.ELF`) and only copies of saves. Never run it against your own saves folder. Hash the save files (`md5`, `sha256sum` or `certutil -hashfile`) before and after each step:

- **Create and save.** From an empty `ms0`, start a new game, make a character and save it to slot 1: `[savedata] saved … (encrypted)`, and `ms0/PSP/SAVEDATA/ULJM05800` holds `PARAM.SFO`, `MHP3RD.BIN`, `ICON0.PNG` and `PIC1.PNG`.
- **Load after a restart.** Close and start again: `[savedata] loaded … (decrypted)`, and *Continue* lists the character.
- **Overwrite.** *New game*, make another character and pick the used slot. *Character already exists. Delete previously saved character?* answered *No* leaves `MHP3RD.BIN` unchanged; *Yes* saves the new character over it.
- **The reminder.** With a save present, set `saves.backup_reminded=` to an older release (or empty) in `settings.ini` and start without `MHP3RD_INPUT_SCRIPT`: the game pauses on *Back up your saves*. *Back up now* makes `save-backups/<date>_<time>/ULJM05800` identical to the save, and the next screen shows where, with *Open the folder* and *Continue*. The next start with the same build does not ask; `saves.backup_reminder=0` or `MHP3RD_BACKUP_REMINDER=0` never asks; `MHP3RD_BACKUP_REMINDER=1` asks every time, and lets a scripted run drive it.
- **Back Up Saves….** In *System*, a timed backup makes a new folder each time. With the timestamp off, the second backup to the same folder asks *Replace the earlier backup?*: *Cancel* keeps it, *Replace the backup* replaces it.
- **Import.** Import a copy of a PSP save (the 100% test save, `ULJM05800/MHP3RD.BIN` encrypted), by browsing or by dropping its folder on the window: the review shows both saves, asks for a backup before anything is written, and *Back up now* reports the folder. *Replace and import* moves the old save to `ms0/PSP/SAVEDATA/.backup/<date>_<time>/`, the imported `MHP3RD.BIN` is byte for byte the source, and *Restart now* reaches character select with the imported characters.

## Reporting

Open a **Test report** issue with the platform, hardware, commit and the steps you reached. If a result changes a cell in [the compatibility table](COMPATIBILITY.md), update the table in a pull request as well.

Useful settings while testing — all described in [the profile README](../profiles/mhp3rd/README.md#configuration):

- `MHP3RD_SCREENSHOT_DIR` and `MHP3RD_SCREENSHOT_EVERY` capture frames to attach to a report.
- `MHP3RD_TRACE_PAD=1` shows whether input is reaching the game.
- `MHP3RD_TRACE_AUDIO=1` shows audio levels and dropped frames.
- `PSPRECOMP_HLE_HISTOGRAM=1` prints which system calls the game made.

## Focused clang-tidy analysis

Stage 3 (#252) uses LLVM clang-tidy **22.1.8**, with hash-checked standalone
wheels for Linux x86_64 and macOS arm64. The explicit checks in `.clang-tidy`
cover suspicious `sizeof`/`memset`, implicit pointer-to-bool conversion,
dangling handles, null string views and use after move. Selected findings and
compilation errors fail the check; style and modernization rules are excluded.
See the [LLVM 22.1.8 documentation](https://clang.llvm.org/extra/clang-tidy/index.html).

From a clean public checkout without generated game code:

```sh
python3 -m venv out/tidy-tools
out/tidy-tools/bin/pip install --require-hashes -r scripts/ci/clang-tidy-requirements.txt
cmake -S . -B out/tidy -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DPSPRECOMP_PROFILE=mhp3rd -DPSPRECOMP_BUILD_TESTS=ON \
  -DMHP3RD_RENDERER=OFF -DMHP3RD_FFMPEG=OFF
python3 scripts/ci/clang_tidy.py
```

The runner selects first-party `src/`, framework tests, profile host and profile
C++ test translation units present in the real compilation database. It does
not invent include paths or feature definitions. Required vendor headers are
parsed; vendor/generated translation units and their header diagnostics are
excluded from first-party enforcement. Each source's target configurations
remain in the database. First-party header findings are reported when included
by an analyzed translation unit. No AOT, overlay or application build is needed.

The Linux hosted job has a 25-minute deadline and each translation unit has a
120-second limit. It uploads per-source logs, elapsed time and a coverage
manifest even on failures. This configuration does not cover renderer-enabled
SDL/Vulkan code, FFmpeg, Windows/macOS-only branches, Android JNI, shaders,
or game-generated code. macOS local runs cover the available native branches;
they are not a substitute for the Linux job or existing platform builds.

When using Apple's compiler with standalone LLVM on macOS, make its implicit
SDK and libc++ directories explicit in the CMake database before analysis:

```sh
cmake -S . -B out/tidy \
  -DCMAKE_OSX_SYSROOT="$(xcrun --show-sdk-path)" \
  -DCMAKE_CXX_STANDARD_INCLUDE_DIRECTORIES="$(xcrun --show-sdk-path)/usr/include/c++/v1"
```

The pinned LLVM 22 frontend supports the current Apple SDK headers; older
standalone LLVM 18 could not parse their newer builtin type traits. Do not
remove those headers or suppress parser failures to make analysis pass.

The runner prepares public headers with the existing CMake generators directly.
It runs only version and NID-table generation from
tracked metadata; it does not compile the game stub, AOT or overlays.

## Complementary Cppcheck analysis

Stage 4 (#253) pins **Cppcheck 2.22.0** by release source SHA-256. Its independent
parser/dataflow analysis complements clang-tidy's focused AST checks with array
bounds, uninitialized variables, null dereferences and resource lifetime
errors. The initial policy blocks first-party `error` diagnostics; `warning`
diagnostics are uploaded for review without blocking. Style, portability,
performance, inconclusive and `--enable=all` checks are not enabled.
See the [official manual](https://cppcheck.sourceforge.io/manual.html).

From a clean public checkout without game-generated code:

```sh
python3 scripts/ci/install_cppcheck.py
cmake -S . -B out/cppcheck -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DPSPRECOMP_PROFILE=mhp3rd -DPSPRECOMP_BUILD_TESTS=ON \
  -DMHP3RD_RENDERER=OFF -DMHP3RD_FFMPEG=OFF
python3 scripts/ci/cppcheck.py
```

The filtered database retains actual compile commands for first-party runtime,
profile host and tests, including each target's include paths and definitions.
The analysis declares C++20 and the Unix 64-bit platform explicitly. Required
vendor headers remain available to the parser, while diagnostics whose primary
location is vendor/generated code do not block first-party changes. No source
suppression or synthetic compile flags hide first-party errors. Reports include
raw XML, progress and a structured first-party summary. The Linux hosted job
is bounded to 25 minutes, with a 15-minute analysis deadline and `-j2`.

This headless configuration excludes Vulkan/SDL renderer branches, FFmpeg,
Android JNI, Windows-specific branches, shaders and game-generated code. It
does not replace compiler warnings, runtime sanitizer tests, clang-tidy or
device validation. Local macOS runs use the Unix model and native compile
commands, rather than claiming Windows/Android analysis coverage.

The runner prepares public headers with the existing CMake generators directly.
It runs only version and NID-table generation from
tracked metadata; it does not compile the game stub, AOT or overlays.

### Cppcheck baseline review

The initial 2.17.1 evaluation analyzed 224 target commands in 52.83 seconds on
Linux and 75.56 seconds on macOS. The final pin uses the current **2.22.0**
release (September 19, 2026), which removed the old false `constStatement`
warning on VIIM's necessary signed-immediate cast. The selected clang-tidy
checks found no first-party issues in the same headless source set. Cppcheck
provides additional bounds/dataflow diagnostics and is tested with a synthetic
out-of-bounds access that must fail the runner.

The current baseline review covers:

- `invalidContainer`, `Kernel::free_block` in `host/kernel/kernel.cpp`: a reviewed false positive.
  `free_block` erases `position + 1`; `position` is before that element and
  remains valid under the [C++ vector erase rules](https://eel.is/c++draft/vector.modifiers#4).
  The runner waives only this diagnostic, file, line and a SHA-256 fingerprint
  of the complete reviewed `free_block` function. The finding remains in raw
  XML and `reviewed_exceptions`. A moved or changed function fails for review.
  A mutation probe changing the erased position verifies that a real invalid
  iterator cannot inherit the exception. Kernel behavior remains unchanged.
- The signal-handler child test's watched texture has static storage to express
  its lifetime explicitly; both expected abort and unexpected success call
  `_Exit`. This is a synthetic harness change, not an application fix.
- The debug test's bounded overlay-name writer now copies the checked prefix
  and pads the remaining bytes in separate loops. The previous strlen-guarded
  ternary was safe but triggered a false bounds error in 2.22.0. It writes the
  same 32-byte field and does not change runtime/game code.
- Advisory `uninitMemberVarNoCtor` warnings concern aggregate records populated
  through explicit initializers (the bindings reference, pack locations,
  user-data items, settings metadata and synthetic test records). They remain
  visible and nonblocking; the adoption does not add constructors or defaults
  across unrelated application code merely to silence the analyzer.

Cppcheck's normal level bounds branch exploration, and `--max-configs=1` bounds
speculative preprocessing per recorded command. Informational limits remain in
reports: a clean result does not mean exhaustive path/configuration coverage.
System C++ APIs use Cppcheck's shipped library models rather than treating its
parser as a replacement compiler frontend.

### Quest translation regression

Follow the [quest translation visual scenario](../profiles/mhp3rd/tests/manual/translation_quests.md)
for bounded human or visual-agent checks with local game data. Run the synthetic
`mhp3rd_quest_translation_latency_tests` through CTest to detect delayed quest
list/detail translation under multiple pending loads.

## Shared device scenarios and manual evidence

For menu regrouping and compact performance displays, use the `settings-menu`
and `performance-overlay` scenarios and the
[checkpoint guide](../profiles/mhp3rd/tests/manual/settings_menu.md).
Record image reviews separately from physical-input confirmation; a boot or
headless test cannot certify these visual checks.

[DEVICE_TESTING.md](DEVICE_TESTING.md) describes bounded copied-fixture scenarios
for local physical hosts, SSH, physical/emulated Android and optional Device
Streaming. Use `make device-scenarios`, `make device-run` and the review CLI to
reproduce bugs with the same expectations for humans and visual agents.
Automatic observations and visual/gameplay assessments are separate; captures
and process startup alone never establish a pass. Save addresses, project IDs
and fixture paths in ignored local configuration, not committed scenarios.

The public Python suite discovers synthetic runner contracts without game data
or cloud access. Hardware/gameplay and human checks remain explicit evidence
gaps. Final release packages use the normal-player checklist; developer quest
shortcuts are diagnostic only.

### Small fixes (#320)

- `mhp3rd_texture_pack_tests`: legacy `quick` hash vectors and row boundaries, compatible PSP/HD game mappings and override priority, arbitrary selected folder names, rejection of unrelated game lists, and installed-pack deletion with preservation of saves, backups and external folders. A linked installed directory is rejected where the platform permits creating a test symlink.
- `mhp3rd_input_tests`: mouse-wheel binding names/chords, fractional steps, opposite directions, bounded queues, invalid deltas and release/reset timing. Renderer/UI tests also capture actual SDL wheel events with modifiers and flipped direction.
- `mhp3rd_touch_tests`: Action D-pad show/hide, direction changes, simultaneous attack input, hidden-direction release and edit-time visibility. Both touch editors still use their independent saved layouts.
- `mhp3rd_renderer_ui_tests`: cancelling and confirming pack removal, renderer hold/reload and external-pack preservation; mouse and touch tab dragging without accidental selection or automatic snap-back.
- Manual: import a legacy `quick` pack and a compatible `ULJM05800` pack, inspect known replaced textures, remove only the installed copy and restart. Bind wheel directions to gameplay actions and try individual and rapid steps. On Android, toggle and reposition the Action D-pad while holding another control, restart to check visibility persistence, and drag the menu tabs in both orientations. Synthetic tests do not establish actual Android touch or haptic behavior.

The font-spacing contracts in `mhp3rd_kernel_hle_tests` use an independently authored narrow glyph with Latin, Cyrillic and Japanese mappings. They verify wider half-width ink, unchanged full-width metrics/line height, cell bounds, bitmap/metric agreement, Sharp Text cell generation and the diagnostic opt-out. Manual comparisons must use the same font, text, internal resolution and game frame.

- Menu navigation and touch geometry: the renderer/UI and touch suites use real SDL fingers, touch-emulated mouse events and synthetic keyboard/pointer input. They check comfortable rows, stable geometry across input-source changes, visible scrollbars, low-window Close Menu bounds, cancelled drags, tap-to-resume, child Back versus whole-menu header close, per-tab scroll restoration, descriptive child paths, the Free Camera-only control guide without toggling the setting, ordinary rows without duplicate help buttons, modal shortcut blocking, vertical-versus-horizontal slider intent and bounded momentum. Density contracts cover framebuffer conversion, phone-height limits and invalid scale observations; a landscape-phone render checks that at least five option rows fit and touch tabs have no horizontal scrollbar. Tab dragging and touch-arrow taps retain the selected section; wide pointer and touch menus retain their centered width limit and scrollable tabs. Footer regressions cover wrapped keyboard hints in short/portrait/wide windows, a long description with real scrolling and preservation while reading it, and separation from the actions below. Captures retain the actual Vulkan-rendered footer, Free Camera guide and menu. Physical Android display scaling, touch feel, rotation and full gameplay remain manual checks. Compare `MHP3RD_MENU_COMFORT=0` and `MHP3RD_MENU_INERTIA=0` when investigating geometry or momentum regressions.

`mhp3rd_renderer_blend_fallback_tests` runs with Auto and GPU interpolation
enabled. It lets Vulkan create both vertex modules, then simulates pipeline
refusal only for the blend module. It checks the startup retry and the next
frame after an in-play refusal, including a real prewarm from a previous run,
cache invalidation, exact RGBA readback and renderer shutdown. The fault
injection is confined to the renderer test executable.

`mhp3rd_renderer_gpu_interpolation_tests` runs the Vulkan primitive contracts with
`MHP3RD_GPU_INTERPOLATION=1` and GPU compatibility mode off. The decoded pose
sequence requests 120 fps to exercise repeated presents. For a game-data check,
use `MHP3RD_CHECK_REPLAY=1` with `MHP3RD_SCREENSHOT_DIR` and inspect midpoint
differences against the CPU reference, especially silhouettes and lighting.
For timings, remove the replay check, enable `MHP3RD_TRACE_INTERPOLATION=profile`
and compare the same scene with both switches off, then with the cache and
finally with both on. Verify that the GPU vertex count changes and check game
speed as well as frame times. Repeat at 30 and 60 fps and on a warmed-up phone
before enabling the experimental path on handhelds by default.

`mhp3rd_renderer_async_match_tests` and `mhp3rd_renderer_serial_replay_tests`
exercise the same public triangles with background matching and with the
original scheduling and batching paths. The fixtures overlap sprites, change
the scissor, flip without idle time and switch back to 30 FPS with a pair
pending. For a Windows timing comparison, keep the same refresh rate, Vsync,
resolution, scene and save copy. Compare `MHP3RD_NO_FINE_PACING=1` against
the default with `MHP3RD_TRACE_INTERPOLATION=profile`. Check late wakes,
missed presents, game speed and maximum frame intervals. Compare
`MHP3RD_ASYNC_MATCH=1` separately with synchronous matching, and record
worker wait time as well as total matching time. Keep `MHP3RD_CHECK_REPLAY`
off during timing runs.

The three `mhp3rd_renderer_plain_alpha_{normal,legacy,refused}_tests` reuse the
bounded primitive/opacity contracts in forced compatibility mode. They cover
alpha rejection, exact RGBA, sampled textures, depth writes/occlusion, rollback
and rejection of the optional alpha-free pipeline. The refused case must log
its fallback to the original plain shader. Public shader-tool tests inspect
SPIR-V instructions: the alpha-free variant contains neither `OpKill` nor
specialization constants, while the tested plain variant retains `OpKill`.

### Adaptive context controls

`mhp3rd_control_context_tests` covers validated task headers, missing/malformed
pointers, hub/quest interface states, validated result overlays, stale/unrelated
and truncated result headers, return to gameplay and snapshot refresh using
synthetic RAM. Real SDL tests exercise result-driven Interface selection, clearing
a captured Bow Arc Shot without confirming the UI, ordinary confirmation and
clean combat input in the next quest. Adaptive gesture tests cover one item selection per contact,
mode transitions, queued-input cancellation and ordinary interface buttons.
Settings and real renderer/UI tests exercise independent context layouts,
manual interface override and editor profile selection.

Check that a fresh configuration uses PSP buttons, then select Adaptive.
In both the village and the hunter's home, check nearby interactions (○ for
speech, □ for objects and doors). Check that the folded map at the home
exit opens Select Destination (△) and the door still exits (□). Test both
Gathering Hall entrances before and after unlocking online play. Expect only
offline entry at first, then Wi-Fi at Interact (✕ online) and crossed-out
Wi-Fi at Evade (□ offline). Check the hand and speech fallback with unknown
prompt data and with `MHP3RD_ADAPTIVE_HUB_PROMPTS=0`. Verify manual
**Interface / Auto** still works.

At the hot spring, check that the spring icon (□) remains available while
standing. Approach a visiting hunter from a Guild Card and move away.
The speech bubble (○) should follow the game's talk prompt. Sit down and
check △ ○ ✕ □ and D-pad gestures. Press □ to stand and verify that walking
controls return without held input.

On a device, check title/character selection, village walking, NPC conversations,
Start, home storage, quest counter and Smithy, then quest Start and supplies.
Finish a quest, navigate rewards and the save prompt, then repeat with Abandon.
Check village movement and a new gathering quest without a large monster: neither
may retain the result layout. Close each menu and verify the gameplay controls return with no held input.
Check a long item swipe and reversal selects only one item; lift for another.
Resize/reposition controls in each context and restart to check persistence.
Android touch, haptics and unrecorded game dialogs need manual verification.


### Adaptive icon and compact-control checks

Run `python3 profiles/mhp3rd/tests/touch_icon_tests.py` to validate both public
SVG manifests, deterministic runtime geometry, semantic colors and rejected
unsupported geometry. `mhp3rd_adaptive_attack_tests` exercises all twelve weapon
profiles, charge/guard release, independent guard ownership, cancellation,
compact command dismissal, utility pulses and portrait bounds. Renderer touch
checks publish equipment through real SDL input and retain an in-backend weapon
icon capture under `--touch-controls`. Manual scenarios still need real weapons:
try Great Sword hold/release; Sword and Shield guard, guarded attacks and item
use; Dual Blades normal/demon attacks; Hammer charge/release; transitions through
menus and areas; saved custom layouts and hidden/moved item HUD. Android
multi-touch, readability, haptics and multiplayer need target-device checks.

### Adaptive compact movement regression

`mhp3rd_adaptive_attack_tests` covers separate immediate sprint and evade,
release/cancellation, secondary ownership, posture changes, custom/hidden controls,
free-space camera tap timing, out-and-back drags, item-to-camera gestures and the
compact comparison switch. `mhp3rd_touch_ui_tests` captures the sheathed layout.
On a phone, verify moving + sprint + separate evade, immediate draw,
sheathing, and camera drag/tap in both village and quest. Synthetic Windows tests do
not establish Android ergonomics or the game's animation acceptance timing.

### Adaptive comfort and editor regression

The adaptive input suite checks bounded padding for small controls, visible-button
priority over a neighbour's padding, a single free-space camera owner, independent
movement/attack contacts, reacquisition after release and item/aim camera arbitration.
Touch UI checks cycle all twelve weapon previews without changing equipment or
saved placements. They drag a control across the screen centre, verify that the
panel stays fixed and ignores pointer input, and restore interactivity on release.
Captures cover the single-piece D-pad (idle, held, diagonal and low opacity),
weapon preview, selected-control help and the translucent drag panel.

On a phone, check the smallest utility buttons, diagonal D-pad motion, two-thumb
movement and combat, camera drags with a second finger, and editing underneath
the panel. The synthetic suite does not validate physical comfort or Android
multitouch delivery.

### Adaptive combo directions

For each weapon except Long Sword and Bow, check the main selector at rest,
while moving, during a combo and in recovery. A confirmed unavailable flick
must disappear and produce no attack. Uncertain directions must stay dimmed
and usable. Repeat on both bowguns' left fire buttons and the guard controls
for Sword and Shield, Lance and Gunlance. On Hunting Horn, check that both
third-note flicks remain usable when the direction is uncertain. Compare
with `MHP3RD_ADAPTIVE_COMBOS=0`. Verify timing on a device.

### Long Sword transition availability

Weapon-state tests construct original synthetic tables (not copied game rows)
to check request-to-action mapping, current-frame prediction, inclusive buffer
boundaries, duration-relative timing, actor overrides, suspension, busy states,
malformed pointers/sentinels, invalid animation values and unknown predicates.
Gesture tests check silent blocked flicks, no lateral override or fallback strike,
window closure, release pulses, unknown fallback and unchanged other profiles.
The real touch/UI suite publishes synthetic actor state through the weapon reader,
checks SDL-to-pad gating, and captures Idle/Combo/Recovery/Unknown arrow states.

On a device, draw Long Sword, hold the movement stick and tap to strike
without stopping. Test thrust, backward fade from idle, side fades after a
strike, recovery, evade, sheathe/draw, area changes and menus. Compare with
`MHP3RD_ADAPTIVE_COMBOS=0`. Late input at both window edges and multiplayer remain
manual requirements. Private frame recordings/replay stay outside Git.


## Adaptive Bow aim toggle

The adaptive input suite covers scope tap/drag cancellation, latched aim without
charging, the main/left shared fire owner, short taps counted by guest reads,
independent camera drags, cancel-before-release ordering, context/posture resets,
custom bindings and the held-R comparison switch. The SDL renderer suite checks
left-fire plus free-camera input, menu recovery and outside-aim up/down mapping.
Rendered geometry checks require a visible up chevron on both aimed fire sticks,
at rest and during Arc Shot, and no down/side hints. The reference capture shows
the moved main/left caps; unit tests cover movement before recognition, isolation
from the unused control, latching and return to each edited centre on lift.
Both fire controls have upward Arc Shot regressions: native charge is preserved,
short/subthreshold/downward/diagonal drags do not become Arc Shot, a second finger
cannot steal the charge, a reversed recognized gesture stays latched, UI polls
cannot consume pending input, and cancellation/results clear Circle. Outside aim,
up sends Circle, down is unassigned (including after lift), and a charged upward swipe keeps
Triangle while adding Circle, with no extra release pulse.
The native pointer-aim fixture runs for both mouse and touch sources.
`adaptive-bow-toggle.bmp` captures the ordinary selector, aimed fire surfaces and
active scope control with synthetic backgrounds.

On Android, draw a Bow in a quest and tap the scope button. Drag free space on
the right while holding the left fire button; aim must move on both axes. Release
to shoot, then repeat using the main fire button. A second fire contact must not
release the first contact's charge. While holding each fire button, charge and
swipe upward: native Arc Shot must activate when the game permits it. Tap the
scope again to exit; check quick up (Circle), ignored down (no coating), and hold
then up (add Circle without discharging the held Triangle). Check charge cancellation, stamina exhaustion,
Evade, sheathing, host-menu entry, scene changes and item/coating selection.
Move/resize/hide the left duplicate in the Quest editor using the Bow preview.
These native gameplay/physical multitouch checks remain manual; passing public
synthetic tests does not certify their behavior. Compare with
`MHP3RD_ADAPTIVE_BOW_TOGGLE=0` when diagnosing a regression.


The camera suite also models native Bow vertical priority when both axes are
requested. It checks that noisy horizontal touch motion is applied each update
without a later catch-up jump, prediction matches the actual cardinal request,
equal-axis and shallow diagonals retain both distances, motion stops/reverses, game
animation gates remain authoritative, and a real mouse regains its prior path.
The regression failed on the previous direction conversion before the fix.
On a device, compare horizontal sweeps with slight vertical drift, vertical
sweeps, diagonals and charging; the automatic test does not certify touch feel.


## Adaptive weapon changes

With Adaptive selected, equip each class in the village. No weapon warning
should appear. Verify movement, NPC interaction and menus, then enter a quest.
Draw the weapon and check the [default gestures](../profiles/mhp3rd/README.md#adaptive-weapon-gestures).
Repeat after changing class and check that held inputs do not carry over.

- Equip two Hunting Horns with different note orders. Check the center
  glyph against the first note, right and down against the second, and up
  and left against the third. Check colors on dimmed and selected arrows.
- Play all three Hunting Horn notes. Compare a left flick with the upward
  slam while moving. Perform and repeat for an encore.
- Leave the movement stick centered and flick left and right with Dual Blades.
  Check that the hunter attacks on the selected side without turning.
- From Lance guard, flick left while moving to poke in place, then up from
  rest to advance. Check both a short and a held counter.
- Tap Gunlance **Reload** once from rest and again from guard. Check that
  R stays held through a fresh ○ press when guard is ready. If guard is
  unavailable until timeout, check that no late reload follows. Test charged
  shell, quick reload with ○ after a shell and full burst after a slam.
  Flick down on guard to keep guarding and down on the main selector for
  Wyvern's Fire.
- Morph Switch Axe and try the discharge sequence in sword mode.
- On each bowgun, use Bowgun Quick Aim Type 2. In a fresh layout, check that
  **Bowgun Scope** is hidden. Flick **Quick Aim** up with quick aim off.
  The stick should stay visible in the scope. Test both a tap and an upward
  flick to exit. Enable **Shown** for **Bowgun Scope** in the Quest layout
  editor, reload the layout and verify the button stays visible. Tap it to
  open and close the scope. Repeat both stick exits with the button enabled.
  From quick aim, check that held R releases before the short R press.
  Check scope with Type 1 and quick aim with Type 3.
- Check **Reload** (△) on both bowguns with aim off, in quick aim and in the
  native scope. Pan with a free finger and shoot with each fire button. Check
  that opening the scope hides and blocks melee on both buttons. A downward
  flick on either should do nothing. Check crouching
  fire with Heavy Bowgun and confirm Light Bowgun has no left flick. Verify
  that evade, item selection, ammo selection, weapon changes and menus clear
  toggled aim. Switch back to Bow and check charging, Arc Shot and coating
  selection. Compare held aim and drag with `MHP3RD_ADAPTIVE_BOW_TOGGLE=0`.

Verify PSP/Action and physical keyboard/gamepad controls separately on the
target device.
