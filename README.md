# Liberty Recompiled (Android) — Community Fix & Optimization Fork

Fork of [`vaduur/LibertyRecompAndroid`](https://github.com/vaduur/LibertyRecompAndroid) (`0.5.9.3`) with story-blocker fixes, major CPU/audio-stutter optimizations, stale radar tile fixes, improved touch controls, macOS build support, and LLVM PGO.

> **Upgrading from official `0.5.9.3`?** This fork uses a different APK signing key. **Back up your `game/` and `saves/` folders** (`Android/data/com.libertyrecomp/files/LibertyRecomp/`) via `adb` before uninstalling the official APK, install this APK, then restore your files.

## What's Fixed & Improved Over `0.5.9.3`

### Story Progression & Rendering Fixes
- **"Lure" rooftop infinite-loading fix** *(ported from [`elripalda/gta4-ps5`](https://github.com/elripalda/gta4-ps5))*: Hooks `sub_824E2D60` / `sub_821CFF10` so stalled allocations temporarily force streaming eviction instead of looping indefinitely under the raised streaming budget.
- **Finale helicopter climb 30 FPS guard** *(ported from `elripalda/gta4-ps5`)*: Temporarily clamps `gta4_frame_limit` to `30` via atomic cross-`.so` coordination while finale scripts poll button taps.
- **Radar / minimap stale-tile fix (`gta4_native_texture_watch`)** *(ported from `elripalda/gta4-ps5`)*: Background hash-probe thread detects memory-modified guest textures (such as streamed radar tiles) so the HUD minimap doesn't get stuck showing stale 3D scene/building buffers.

### Audio Stutter, CPU & Heat Optimizations
- **Eliminated 1 ms alertable polling** *(from [`santiquiroz/gears-of-war-2-pc-port`](https://github.com/santiquiroz/gears-of-war-2-pc-port))*: Fixed `threading_posix.cpp` so `AudioSystem::WorkerThreadMain` (`WaitAny(..., alertable=true)`) and alertable sleeps wait on condition variables instead of waking 1,000×/sec.
- **Timer queue & vblank polling fixes**: Replaced `disruptorplus::spin_wait_strategy` in `timer_queue.cpp` with `std::condition_variable`, and replaced the 1 ms vblank fallback loop with next-vblank sleep.
- **`SDLAudioDriver` callback lock fix & frame pool**: Scoped `frames_mutex_` to O(1) queue/pool pointer transfers (eliminating contention between `Audio Worker` and `AAudio` callbacks) and pre-allocated 32 audio buffers in `Initialize()`.
- **Write-watch `/proc/self/maps` fast path** (`mmio_handler.cpp`, `xmemory.cpp`) & **`ctx.global_lock_depth`** (moved guest interrupt lock depth out of `thread_local` into `PPCContext` padding).
- **`-Wl,-Bsymbolic-non-weak-functions`** across shared targets (`librexruntime.so`, `librexgpu-gta4-native.so`).
- **LLVM Profile-Guided Optimization (PGO)** *(release APK)*: Built with merged `libmain` + `rexgpu-gta4-native` `.profraw` profiles recorded from real Algonquin driving and combat.

### Touch Controls Overhaul (`gamepad` layout)
- **Fixed Left Stick** locked to its resting position (no longer spawns dynamically under missed taps).
- **Restricted Right Stick spawn zone:** Only spawns in the upper-right area (`x >= 0.50`, `y <= 0.62`), preventing accidental stick spawns when tapping near `A`/`B`/`X`/`Y`.
- **+10% larger sticks** for finer analog control.
- **Phone-keyboard-style button padding & nearest-button snapping** on `A`/`B`/`X`/`Y` (`1.50×` capture radius) and `D-Pad` (`1.65×` capture radius) while keeping the drawn circles clean.
- **Context-aware Right Stick sensitivity:** `0.70×` sensitivity by default and while driving, automatically switching back to `1.00×` when **aiming on foot**.

### Build Support
- Added **macOS (`Darwin`)** host support to `os/android/scripts/` (`env.sh`, `setup_host_tools.sh`, `build_driver_proxy.sh`, `build_native.sh`, `build_apk.sh`) and `materialize_symlinks.py`.

## Known Notes
- Tested on **Snapdragon 8s Gen 3 (Adreno 735)** using the **System** Vulkan driver (`arm64-v8a`).
- If you hit a freeze when jumping into water (e.g., during *"Waste Not Want Knots"*) on Qualcomm's System driver, turn **Water Reflections Off** in the in-game Display menu or switch to the bundled **Turnip** driver.
  
---

## Device requirements

| | Requirement |
|---|---|
| **GPU** | **Qualcomm Adreno 6xx or 7xx** (Snapdragon). Developed and tested on the Adreno 650. **Adreno 8xx: experimental since 0.5.7.5**, see below. **ARM Mali: very early experimental, not supported by the developer, since 0.5.9.3**, tested only on a Pixel 7, see below. |
| **SoC** | Snapdragon 865 class or faster recommended (SD 865/870/888, 8 Gen 1/2/3, 8s Gen 3, …). |
| **CPU** | arm64 with ARMv8.2-A (the build uses LSE atomics). ARMv8.0 chips such as the Snapdragon 835 crash on start. |
| **Android** | Android 10 (API 29) or newer, 64-bit. |
| **RAM** | 8 GB recommended. 6 GB is untested. |
| **Storage** | About 7 GB for the installed game, plus room for the disc image while installing (about 15 GB free in total). |

**Not supported:**

- **Samsung Xclipse GPUs** (Exynos 2200 and newer).
- **PowerVR GPUs**, Huawei Maleoon and anything else that is not an Adreno or a Mali.


## Credits
Licensed under **GPL-3.0**. Built on the work of:
- [`vaduur/LibertyRecompAndroid`](https://github.com/vaduur/LibertyRecompAndroid) & [`OZORDI/LibertyRecomp`](https://github.com/OZORDI/LibertyRecomp)
- [`elripalda/gta4-ps5`](https://github.com/elripalda/gta4-ps5) (`"Lure"`, Finale 30 FPS guard, `gta4_native_texture_watch`, `ctx.global_lock_depth`)
- [`santiquiroz/gears-of-war-2-pc-port`](https://github.com/santiquiroz/gears-of-war-2-pc-port) (`ReXGlue` 1 ms polling, timer queue, write-watch fast path, `-Bsymbolic-non-weak-functions`)
- [Liberty Recompiled](https://github.com/OZORDI/LibertyRecomp) by OZORDI and contributors, and the
  [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) it is built on. Almost all of the hard work
  of recompiling GTA IV is theirs. This fork adds the Android platform layer and the Android
  performance work.
- [Mesa Turnip](https://docs.mesa3d.org/drivers/freedreno.html), the open-source Adreno Vulkan driver.
  The bundled build is StevenMXZ's Turnip 26.3.0-R6.
- [libadrenotools](https://github.com/bylaws/libadrenotools) by bylaws, which loads a custom driver
  into an app.
- The Vulkan driver proxy comes from [skate3-android](https://github.com/andrewnakas/skate3-android)
  and [skate3-pocket](https://github.com/AlanConstantino/skate3-pocket).
- [SDL3](https://github.com/libsdl-org/SDL) for the Android activity, input and audio.
- [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) by StevensND, a ReXGlue port of Need for Speed:
  Most Wanted to the Nintendo Switch and a great reference for running a ReXGlue recompilation on
  weak hardware. Our direct-calls tool (`gta4-recomp/tools/direct_calls.py`) is adapted from their
  `llamadas_directas.py`. Their work on game busy-waits and thread placement led to this port's
  frame-wait hook and thread pinning experiments.

Grand Theft Auto IV is a trademark of Take-Two Interactive Software. This project is not affiliated
with or endorsed by Rockstar Games or Take-Two Interactive.
