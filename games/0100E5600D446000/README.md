# Ni no Kuni: Wrath of the White Witch

## Android 1.0.2

To build it from your dump and the shader file of an earlier build, use the [Ni no Kuni Android recipe](../../recipes/ni-no-kuni/README.md).

The experimental profile runs the AArch32 update through Dynarmic and replays NVN through Vulkan. On the Lenovo Legion Y700 TB323FU, New Game on Normal played the opening movie and reached controllable gameplay in Motorville. The difficulty menu, dialogue and tutorial text render with the packed texture format fix. The opening and Motorville runs increased the translated shader bundle from 36 to 115 stages. The route through Phil's conversation, the town map and Oliver's house added 25 stages. All 25 passed `spirv-val`, and the original 115 entries were byte-identical. The expanded bundle loaded on cold launch and rendered the full Motorville map. The APK and app-private data used adopted microSD. Game data and test records used portable microSD.

### Recheck, 2026-12-27

The 45-second walk below now averages 29.5 displayed FPS in the tablet's Balance mode, against 5.5 to 5.9 before. The game asks for 30. 17 frame gaps were over 50 ms, the longest 91.7 ms and the 99th percentile 58.3 ms, with no sound gaps. The faster translator and the shared graphics memory came with [Valkyria Chronicles](../0100CAF00B744000/README.md#fixes-this-game-needed). The figures in the next section are from the older builds.

A check added on 2026-12-10 stopped the game on the way to the title: a freed memory pool was still named by an old texture slot, and the host refused the call ([fix](../../docs/engine/reference/nvn-objects.md#a-memory-pool-freed-while-an-old-texture-slot-names-it)).

The title, the opening movie and Motorville were checked. The night scene, saving and everything after them were not played again.

### Motorville frame pacing

The 45-second route walks Oliver back and forth outside Leila's Milk Bar after the talk tutorial. SurfaceFlinger measured 5.51 displayed FPS with the game's original present interval, with a median displayed frame interval of 183 ms and a 95th percentile of 192 ms. Median frame work was about 180 ms and GPU execution took about 7 ms. A trial with the 60 FPS overlay setting and Dynarmic's larger default code cache measured 5.60 FPS. The build uses the 16 MiB code cache.

A repeat with CPU instrumentation measured 5.59 displayed FPS. Across ten five-second samples of the walking route, the median time spent inside Dynarmic was 93% of wall time. The guest audio decoder and mixer together accounted for about 57% of wall time. The Android profile remains experimental pending gameplay performance and later-game validation.

The native memory fill trial averaged 5.57 displayed FPS on the same route. In a separate trace of that build, 755 of 5,020 CPU samples landed in guest memory read and write callbacks. The inline memory trials faulted during loading before reaching Motorville.

The AArch32 Android builder accepts `--release` to strip the native host and package a non-debuggable APK. The release APK reached Motorville through touch input, ignored the developer control file, and averaged 5.61 displayed FPS over the walking route.

With the Android Dynarmic builder's `--coalesce-vld1` option, the release APK averaged 5.86 displayed FPS, up 4.4% over the stock release. The median displayed frame interval dropped from 175 to 167 ms and the 95th percentile dropped from 183 to 175 ms. The 99th percentile rose from 208 to 225 ms in this run. The first trial with a debuggable build measured 5.90 FPS. The option combines adjacent guest RAM reads in the SDK's SIMD audio loops. The release with the cache-wrap safeguard also averaged 5.86 FPS over 264 displayed frames.

An AudioOut diagnostic paced the registered buffer-release event from the host queue. The guest never waited on or cleared that event during the measured route, and the run averaged 5.62 displayed FPS. The output queue received about 189 kB/s of stereo PCM during movement, close to the 192 kB/s expected at 48 kHz. The release run still recorded intermittent audio underruns.

### First save point

The release build reached Oliver's house and played the dialogue inside. The transition after the conversation at the front gate stopped with a guest memory fault at `0x00f0510c`, reporting address `0x012de030` in executable game code. The stopped routine starts with a register push. An isolated replay of the call and prologue passed on stock and coalesced Dynarmic. A second playthrough with the expanded shader bundle faulted in the same transition at `0x00481490`, accessing `0x23df4dbc` on the main thread with stack pointer `0x6f0ffba0`. Both playthroughs ended before writing a save. Fatal AArch32 logs now include the guest thread, stack pointer, frame pointer and CPSR.

A standalone AArch32 regression confirmed that a code-cache wrap could leave a stale JIT return target. The Android Dynarmic builder now applies the dispatcher fix. With that build, the nighttime transition completed, the first save prompt opened, and the game committed a save atomically on the adopted microSD. After force-stopping and relaunching the app, Continue returned Oliver to the upstairs landing in his house at night.

### Found on this game

- [A memory pool freed while an old texture slot names it](../../docs/engine/reference/nvn-objects.md#a-memory-pool-freed-while-an-old-texture-slot-names-it).
- [The AArch32 movie decoder uses the host backend](../../docs/engine/reference/movies.md#the-aarch32-movie-decoder-uses-the-host-backend).
- [AArch32 cache wraps invalidate saved JIT return targets](../../docs/engine/reference/memory.md#aarch32-cache-wraps-invalidate-saved-jit-return-targets).
- [AArch32 VLD1 reads adjacent words together](../../docs/engine/reference/memory.md#aarch32-vld1-reads-adjacent-words-together).
- [AArch32 thread startup preserves the higher-priority caller](../../docs/engine/reference/threads.md#aarch32-thread-startup-preserves-the-higher-priority-caller).
- [AArch32 GetInfo reports the process core mask](../../docs/engine/reference/threads.md#aarch32-getinfo-reports-the-process-core-mask).
- [Vulkan packed texture formats keep their full enum values](../../docs/engine/reference/rendering.md#vulkan-packed-texture-formats-keep-their-full-enum-values).
