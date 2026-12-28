# Switch 2 titles

For the December 2026 Ocarina of Time reconstruction experiment and plans to detect and select DLSS, NDSR and other upscaling backends across both Switch generations, see the [cross-game upscaling pipeline](UPSCALING_PIPELINE.md).

**Current checkpoint (2026-11-10):** Mario Kart World's Android atlas now covers the offset/gather operations found in its shader census: 15,750 GPU checks pass and all 21 real programs convert, validate and load. A Mac attachment trace exposed a missing integer fragment-output adaptation, now fixed and checked with 88 GPU readbacks. Fourteen pipeline checks cover twelve observed attachment contexts, including both possible original depth precisions. See [results and limits](../nxnative/dm/games/0400C3F00006E000/README.md#android-offsetgather-and-attachment-parity-2026-11-10).

The preceding shader storage change saved about 1.26 GiB in a complete shader-subset loading benchmark. Sampling, driver, atlas, captured-terrain and draw regressions still pass. Next build the Android profile and attempt a bounded scene with the overlay. Full-game RAM/FPS and the **9–10 GB target remain open**; the complete Mac renderer is preserved. [Reproduction](../probes/README.md#offset-gather-and-typed-attachments). The shader census and emulator measurements below are historical snapshots.

What a Switch 2 game's files mean for this port, measured on Mario Kart World 1.8.0 (program id `0400C3F00006E000`, dump layout: `exefs/` + `romfs/`).
The `porter` refuses such a game with `… is a Switch 2 program (its id starts 0400)`, naming this page. Nothing here is emulated or shipped: it says
what the engine already reads and what a port would still need.

## It is another console, not another game

| | Switch 1 | Switch 2 |
|---|---|---|
| Program id | `0100…` | `0400…` (the high byte is the console) |
| System services | Horizon 1.x: `fsp-srv`, `nvdrv`, `vi` | plus `nvsrv`, `gsv`, `gpu`, `vi2`, `syncpt`, a Switch 2 ACID in the NPDM |
| Graphics API | NVN | NVN2 over NvRm: GPU-visible memory handed to the game, its own channel/TSG ioctls, semaphored pushbuffers |
| Shaders | Maxwell SASS in a control section and a code area | Ampere (SM86) SASS: 16-byte instructions, a 0x80-byte SPH in front of them, a Turing+ macro (MME64) command stream |
| Memory | 4–8 GiB | a 12 GiB layout plus 8 GiB for the graphics server; a title plans ~9.5 GiB |

`porter` runs a Switch 1 title's own arm64 code against the host's Horizon/NVN stand-ins, so every row above is a surface the host would have to
implement. The engineering log for that surface, one row per problem solved, is the Eglantine project's `NX2_NOTES.md` (150+ rows; Eglantine is the
GPLv3 Switch 2 fork of Eden/Yuzu that runs a title on a PC by lowering Ampere code onto a Vulkan renderer).

## What already works here: the shaders

A Switch 2 game ships its shaders as `.bfsha` archives — `FSHA` wrapping a `BNSH` (`grsc` block), the same container as Switch 1 games, which
`dm/gfx/tools/shader_split.py` has read for years (Mario Kart 8 Deluxe: 29,650 shaders out of the same archives). Only two things differ:

- the program's stage slots are 0x20 bytes apart instead of 8, and the stage is named by the control section (`+0x56`) and the code area's SPH
  rather than by the slot's index (`bnsh_program_slots`);
- the code inside is Ampere, which `dmsh_xlate` already decodes (`arch: sm86`, `dm/third_party/ryujinx/.../Decoders/DecoderAmpere.cs`) and turns
  into SPIR-V or MSL like any other shader.

`dm/games/0400C3F00006E000/` is this dump's game profile: `shader_split.py` over its RomFS and then the Android chain's `shader_vk.py`, so the numbers
below are the ones a port would carry, not a sample. On Mario Kart World 1.8.0 (2026-11-05, one machine):

| | |
|---|---|
| shaders (split) | **11,603** — 7,301 pixel, 3,560 vertex, 729 compute, 13 domain — in 5,180 variation pairs, from 54 files: `Shader/*.Nin_Ounce_NVN2.bfsha.zs`, one `.sarc.zs` of agl `sharcb` packs, `Lib/agl/agl_resource…sarc` (3,924 alone), the effect set and the UI layouts |
| **SPIR-V (Android chain)** | **11,577 of 11,603 build (99.8%)**, a 495 MB `shaders.dmsv` bundle |
| the 26 that do not | every one is a **task or mesh program** (`ISBERD`/`ISBEWR`): NVN2 draws some geometry with a task program in the vertex slot and a mesh program in the tessellation slot, each writing its vertices into a stage buffer (Eglantine's `NX2_NOTES` rows 89 and 97) |

`devtools/nvn2_shader_census.py` is the same measurement without a profile, for a dump that has none.

Two instructions the decoder lacked were added on the way: `UP2UR` (`0x883`, 29 of the pixel programs) and `SURED.D.2D.ADD.U32` (`0x59f`, one race
compute). The third pair, `ISBERD`/`ISBEWR`, is refused by name rather than decoded: it only appears in task/mesh programs, and reading it as a store
would have made those programs "build" into shaders the host cannot dispatch. Changing the translator moves the chain version (`dmsh_chain.lock`,
`dm/gfx/nvn/dmsh_chain.h`), so the next port rebuilds every shader it packs.

Naming the files after shaders is not enough: the effect set (`Effect/static.Nin_Ounce_NVN2.esetb.byml.zs`) alone holds 1,017 compute programs, and
`Lib/agl`'s resource pack 3,924 shaders that a pass over `Shader/` alone reports as nothing. Three Switch 2 titles already have split shader tables in
this tree (`dm/games/040074A01BF12000` Donkey Kong Bananza, `04007EF01F8AE000` Fire Emblem Fortune's Weave, `0400380020056000` Splatoon Raiders).

An agl `sharcb` pack is read by walking its 16-byte entry records at a 4-byte stride, which can pair one entry's control section with another's code
area; one such window in `DrivePassShaderDefault.sharcb` named a compute stage over a code area that opens with a vertex SPH. That pairing is now
refused (`nvn2_stage`) rather than handed to the translator.

So the shader half of a Switch 2 port is not a research problem: 99.8% of this title's shaders build with the toolchain that is already in this tree,
and what is left is a pipeline this host does not have rather than a decode gap. What is missing is everything the shaders sit on — the NVN2 command
stream, the GPU memory model and the services above.

## What a port would still need

1. **The NvRm surface**: device open, address spaces, channels/TSGs, GPU-visible memory (`nvsrv`, `gpu`, `gsv`), and the identity mapping of GPU VA
   to CPU VA a Switch 2 title assumes — not nvhost-as-gpu.
2. **The pushbuffer**: NVN2 submits with semaphored acquires, 4-byte releases, inline-to-memory subchannels, callable buffers and Turing+ macros;
   driving a Vulkan queue from that is the largest single piece (Eglantine's `NX2_NOTES.md` rows 42–66 and 130–152).
3. **The services**: `vi2` (layers, presents, fences), `syncpt`, the newer `am` commands, audio's `aud:u` style entry.
4. **A task/mesh pipeline** for the geometry drawn that way (`ISBERD`/`ISBEWR`): Vulkan's `VK_EXT_mesh_shader` or Metal's mesh stages, with the
   stage buffer those two stages hand each other. Mario Kart World's 26 programs above are exactly those draws; Ocarina of Time has **845** (below).
5. **Memory**: a title that plans 9.5 GiB does not fit a phone today, and Mario Kart World's dump above needs 22 GB of RomFS on the device (the data
   pack would be pushed whole). Measured in an emulator, it does *not* survive a smaller reported total: given 10 GiB it touches memory that only
   exists in the 12 GiB layout and never reaches its shaders (see below). The total is therefore fixed, and a port needs a host that can back it.

Two facts make the work bounded rather than open-ended: the shaders build (above), and running the title's own arm64 code means no CPU emulation is
needed once the services answer — the same trade this port already makes for Switch 1.

## Running the census

```
python devtools/nvn2_shader_census.py "/Volumes/Data/Switch/Mario Kart World"          # counts, opcodes, translator pass/fail
python devtools/nvn2_shader_census.py <folder> --json census.json --top 20
python devtools/nvn2_shader_census.py <folder> --any                                  # scan every file, not just the shader archives by name
```

It needs `compression.zstd` (Python 3.14+, or `backports.zstd`) and, for the last section, the built translator
(`nxnative/dm/gfx/tools/dmsh_xlate_bin/dmsh_xlate`; build it with `dm/gfx/tools/dmsh_build.py`). A failure there is an Ampere instruction the
translator cannot decode or emit yet, and it names it.

## On a device: does the driver compile it?

A translator's SPIR-V is not a driver's answer, so `probes/vksh.c` takes a `shaders.dmsv` bundle to an Android device and compiles it there: every entry
becomes a shader module, each compute program a compute pipeline (empty layout — the code is what is under test), and with `--pairs` each
vertex/pixel pair a graphics pipeline (dynamic rendering, one colour attachment, no vertex buffers). Every optional feature the device reports is enabled,
or a refusal would say nothing about the shader.

Measured on a Lenovo Legion Y700 (SM8850P, Adreno 840, driver 512.842.31, Vulkan 1.4.295), bundle of 11,577:

| | |
|---|---|
| compute pipelines | **729 of 729 compile** |
| graphics pipelines | **5,180 of 5,180 pairs compile** |
| before the padding | 5,124 of 5,180 compiled; the 56 that did not failed with `VK_ERROR_UNKNOWN` while both their modules were created, and the failure followed the *pair*, not a shader — re-pairing each failing pixel stage with a known-good vertex stage flipped 47 of 112 to success. That is the stage-link defect the Mac chain fixes with `dmsh_build.vs_pad` (331 of 9,043 pairs before it); `dmsv_pad.py` is the SPIR-V side, and padding 40 vertex shaders with 40 outputs closed all 56 |
| `VK_EXT_mesh_shader` | **present** — the 26 task/mesh programs are feasible on this GPU, so that gap is the host's, not the device's |
| `VK_EXT_fragment_shader_interlock` | **absent**, though all 7,301 pixel shaders declare `SPV_EXT_fragment_shader_interlock`; they compile without it, so only a shader that *uses* the capability would be refused |
| BC1–BC7 | sampled, filterable and blittable, which is what a Switch title's textures need |

```
aarch64-linux-android29-clang -O1 probes/vksh.c -o vksh -lvulkan
adb push vksh shaders.dmsv shader_pairs.tsv /data/local/tmp/mkw/ && adb shell /data/local/tmp/mkw/vksh shaders.dmsv --pairs shader_pairs.tsv
```

## The emulator side

`NamelessSaint8/mkwsw2` is Eglantine's `nx2` branch with Mario Kart World fixes on top (`mkw-eglantine`), and Eglantine keeps an Android frontend
(`src/android`, per-SoC presets in `CMakeLists.txt`) with `hesanaltdoesgithub/Eglantine`'s `nx2-android` branch building an APK. That path runs a title
on a phone as an emulator; this port's would run it natively. They share the shader tooling above and nothing else.

It is also the only host that executes a Switch 2 title today, which makes it the one way to ask what the port's fifth requirement costs in practice.
Measured on the same Y700 with the whole 22.9 GB dump in place (206,344 files), best run:

| | |
|---|---|
| memory layout | forced to 12 GiB by the emulator for any `0400…` program (`core.cpp`) |
| shaders lowered | 1,186 |
| pipelines | 201 graphics, 15 compute, 0 task/mesh |
| audio | ~45 s, at real time |
| then | no further progress, in one of two shapes: `VK_TIMEOUT` / `VK_ERROR_DEVICE_LOST` uncaught on the Vulkan worker thread, or a silent stop with every thread asleep after the last `nx2:gpu` submit |

The cause is memory, and the logs say so directly: `lowmemorykiller` logs continuous low-pressure events through the run, and the GPU waits then expire.

| | |
|---|---|
| guest (sizes its heap from the reported total) | ~9 GB |
| emulator overhead | ~1.0 GB |
| Android underneath | ~3.8 GB |
| host | 15.6 GB, ~15.2 GB usable |
| peak resident, 3× internal resolution | 10.81 GB, `MemFree` 16 MB |
| peak resident, 1× internal resolution | 9.79 GB, `MemFree` 33 MB |

So the arithmetic closes to ~13.8 of 15.2 GB, and the margin is spent by page cache: the title streams 22.9 GB of RomFS through the kernel while the
guest holds its heap. Dropping the internal resolution from 3× to 1× is worth about 1 GB and did not change the outcome alone.

Three things were ruled out rather than assumed:

- **the shaders**: the Khronos validation layer, enabled on the device for a full run, reported nothing about them — only pre-existing
  `vkCmdDrawIndexed` / `vkCmdEndQuery` misuse in the emulator itself;
- **a 16-bit storage-write path** the emulator takes on Qualcomm drivers, whose helper function it defined under a different condition than it called
  it (fixed; the stall reproduces with the retry loop removed, so it was not the cause);
- **a smaller reported total**: presented with 10 GiB, the title logs 62 `Unmapped InvalidateNCE … @ 0x0` straight after the Switch 2 `InfoType 33`
  queries and never reaches shader compilation. It sizes its heap from the total and then addresses memory that only the 12 GiB layout provides.

For this port that is the useful answer: the ~1 GB of emulator overhead is real, so a native host fits where this one does not, but it is small next to
a 9 GB guest — a 16 GB device stays marginal and a 24 GB one is comfortable. Two operational notes for reproducing it: a setting in Eglantine's
`config.ini` only takes effect when its companion `key\default` line is also flipped, and any rebuild of the shader translator moves the bundle
(`dmsh_chain.lock`).

## A second title: Ocarina of Time (0400486024DEC000, 2026-11-09)

The Mac host now has a profile for *The Legend of Zelda: Ocarina of Time* (Switch 2, dump of update 1.1.1) beside Mario Kart World's: its shader set is
measured and the host boots it to `nnMain` and its first NVN2 setup. The full record is the [profile's README](../nxnative/dm/games/0400486024DEC000/README.md).

**Ocarina of Time's RomFS is compressed with zstd dictionaries, and the first census found no shader at all because of it.** Every `.zs` names one of
four dictionaries in `Pack/ZsDic.pack.zs` (IDs: 1 `zs.zsdic`, 2 `bkprb.zsdic`, 3 `bcett.byml.zsdic`, 4 `pack.zsdic` — the ID is in each dictionary's
own 0xEC30A437 header, not its SARC order). `shader_split` already read such frames for Tears of the Kingdom; `nvn2_shader_census.py` did not load the
table, so every asset was skipped with `Dictionary mismatch` and the run ended with "no BNSH program under …". It now loads the pack and opens a frame
with the dictionary it names, and refuses a frame naming a dictionary the pack does not have rather than aborting the census.

| Ocarina of Time | |
|---|---|
| files holding shaders | 13 of 8,184 candidates |
| stage programs | **122,083** (57,085 vs, 60,612 ps, 3,566 ds, 820 cs) in **33,939 unique** |
| translator (arch sm86) | **33,056 of 33,939 (97.4%)** |
| failures | **845** task/mesh (`Ampere 927`, ISBERD/ISBEWR), 22 opcode `243`, 10 `f8c`, 6 `3a9` |

So the shader side holds on the same terms as Mario Kart World's, with the task/mesh gap much larger in count: Ocarina of Time draws with mesh shaders as
a matter of course, and 845 of its unique programs are task/mesh. The 38 remaining failures are ordinary unimplemented Ampere instructions, two thirds of
them compute. 122,083 stage programs is about ten times Mario Kart World's 11,603, so the first full build is long even at 33,939 unique programs.

**Boot: two walls, both bounded.** Splatoon Raiders' memory split gave Ocarina of Time a 4.75 GB heap for a title that asks `SetHeapSize 0x18ce00000`
(6.22 GB), so the profile took Mario Kart World's reservations and the host reports `[mem] heap 6.70 GB (heap region 8.50 GB)`. The run then reaches
`nnMain`, mounts the RomFS, is answered `nvnDeviceGetInteger` as NVN2 API **231.40** (SDK 22), creates a 2560x1440 swap chain of 3 textures at interval
1, allocates its address regions and uploads CPU-written textures. The dump's `main` is ZBIC-compressed, so the tooling needs the optional `zbic`
package; its `sdk` is `nnSdk-Generic_22_2_8`, newer than Mario Kart World's SDK 21.4.0 and Donkey Kong Bananza's 20.5.19.

The split then finished (56,339 unique programs, 39,776 variation pairs). **Correction, 2026-11-09: the 2,376 libraries were not the wall.** A targeted
build of exactly the requested keys produced **2,324 of 2,376** (all 52 misses are `Ampere 927` task/mesh); booting on that cache gave **0 load
failures** and the same `nn::diag abort` (Result `0xa99`, `sdk+0x1f61ac`). The line immediately before it is `[RED] sf: the game connects to service
auddmg:u itself, which the host does not serve` — the Switch 2 audio device manager, which the SDK does not register. Serving the session and its HIPC
close moves the failure one step on: `auddmg:u` command 0 returns an object, the host's generic session answers objects and handles with zeros, and the
client dereferences null (`SIGSEGV at sdk+0x2ace08`). The manager's command set is recorded in the profile note; the title still has not drawn a frame.

The census is `devtools/nvn2_shader_census.py "/Volumes/Data/Switch/Zelda Ocarina of Time/dump" --json .gamedump/OcarinaOfTime/census.json` (8m37s on
this Mac), and `dm/tools/tests/test_zs_dict.py` covers the dictionary path with a synthetic pack.

## On the native host: where Mario Kart World's port stands

The Mac host is built per profile — `make GAME=<id>` generates `game_profile.h` from `dm/games/<id>/game.tsv` — and a Switch 2 profile needs four keys a
split-only one does not carry: `mem_reserve`, `mem_alias`, `mem_stack`, `app_pool`. They are host address-space reservations rather than values the title
reports, so Mario Kart World's are first-pass numbers read off the 12 GiB layout: a 20 GB reserve (12 GiB plus the graphics server's 8 GiB), a 16 GB
alias, a 256 MB stack and a ~9.5 GiB application pool. Nothing has been measured against them yet; the profile says so where they are defined.

With them the port gets further than the shader tables alone suggested:

| | |
|---|---|
| `tools/patch_nso.py` | accepts all four Switch 2 NSOs unchanged — `main` 35,422 sites, 1.5 MB patch area; `sdk` 22,637; `subsdk0` 3,231; `subsdk1` 492 |
| loader | maps and relocates all four (`main`: 275,810 `relr`, 3,986 abs/glob, 1,220 jump; `sdk`: 922 symbols bound to `main`) |
| execution | `guest_main` runs and makes 33 supervisor calls, then faults |

```
CRASH sig=11 addr=0x2040 pc=sdk+0x158250 lr=sdk+0x15d8d4
bt: sdk+0x15f6f0  main+0x84a50  main+0x84988  guest_main+0x2e8  main+0x10c
```

The registers name the input rather than just the symptom: the guest registers a 54 MB range at guest address `0x2000` — `x1=0x2000`, `x2=0x35ff000`,
recorded as `{0x2000, 0x3601000}` through a global at `main+0x37790d0` — and the first store into it faults. The guest's own validation accepted the
pair (non-zero, page-aligned, slot free), so the base was read out of a structure as though it held an address. Its startup path asks for the range
through `main+0x84978`, which takes an out pointer and the 54 MB size.

Two hypotheses are excluded on the way to the real one. The rewriter's skipped `AllocateAddressRegion` alignment patch is a **version gap**, not an
oversight: the module is `nnSdk-Generic_21_4_0` (SDK 21) and that rule matches SDK 20's code shape. And no address region is allocated before the
fault. Naming the call sites resolves the rest, because each one is an import:

| | |
|---|---|
| `main+0x84978` | `nn::os::AllocateMemoryBlock(&block, 0x3600000)` — returned **`0x1000`** |
| `sdk` | a 24-byte trampoline through a pool pointer at `0xe25fa0` |
| `sdk` | `nn::os::detail::MemoryHeapManager::AllocateFromHeap(out, size)` |
| `main+0x84a10` | `nn::mem::StandardAllocator::Initialize(0x1000, 54 MB, false)` → registers `[0x2000, 0x3601000)` |

The base was not a Switch 2 unknown at all: **it was this profile's first-pass memory plan.** This host gives the heap whatever the reserve has left
after the alias region and the stack, and a 20 GB reserve left only 3.5 GB. The title's first `SetHeapSize` asks for `0x1fe400000` (8.16 GB), so it was
refused (`SetHeapSize OOM: req 0x1fe400000 > cap 0xe0000000`) — and with no heap the SDK's block allocator returns `0x1000` and the allocator's first
store faults. Sized to 25 GB, which leaves 8.5 GB of heap:

| | |
|---|---|
| `SetHeapSize` | accepted — `[mem] heap 7.97 GB (heap region 8.50 GB)` |
| first address region | `1 address regions live`, ending `+1.00 GB` into the 16 GB alias region |
| module initialisers | all of them — `main` 2,960 entries, `sdk` 88, `subsdk1` 4 |
| `nnMain` | **reached** |

Two things this measurement corrects, both of which this page asserted first: the crash was not a Switch 2 structure left unpopulated by the host, and
the numbers in a first-pass memory plan are load-bearing rather than provisional detail.

With the RomFS mounted as `DM_ROMFS` the run leaves the loader behind — 164 supervisor calls, guest threads, an NVN shader lookup — and then keeps going,
because the two things this page blamed next were both fixable:

| | |
|---|---|
| the shader cache the host asked for | it was never built, because `dmsh_build.py` opens `shader_map.tsv.conflicts.tsv` and digests it, so a profile without that table both fails and computes a different chain version than the header carries (`0bfb…` against `5f4f…`). With the empty table every profile from `scripts/build_ipa_from_nsp.py` gets, the Mac chain builds **11,577 of 11,603** — the 26 are the task/mesh programs, the same count the Android chain reaches — plus 7,213 alpha-test, 570 logic-operation and 3,485 pulling libraries, none failing to compile. The host then misses **no** shader, where it previously reported five on a single screen |
| `chat:u` | served by the host session mechanism, and its first command answered with an out object rather than zeros, which clears the null dereference in `nn::chat::detail::InitializeUserService` |

What stops it now is the port's own surface rather than plumbing:

```
0x6c1cb0  bl  _ZN2nn3gsv14GetUserSessionEv      ; nn::gsv::GetUserSession() → null
0x6c1cb8  bl  _ZN2nn2os12SdkMutexType4LockEv    ; Lock(null) → SIGSEGV, pc sdk+0x171ef8
```

`nn::gsv` is the Switch 2 graphics server. The call arrives from `nn::chat::gsv::GetMetadataStreamGeneration` on the guest's `Prepare Thread`, and the
session is null because the host has no `gsv` code at all and no `nx2:gsv` connect is ever attempted. That is requirement 1 of "what a port would still
need", met for the first time from the native side — and reading the SDK says what "providing it" means, which is not a service to answer:

- **there is no `nn::gsv::Initialize`.** gsv is *booted* — `BootWithTransferMemory(MemoryRegion, void*, size)` (`sdk+0x488580`) and
  `BootWithRemoteMemory(MemoryRegion)` (`sdk+0x4887a0`) — and neither is called anywhere in `sdk`, so on hardware the system has already booted the
  server before a title runs and the title only reads it back.
- The read-backs are three accessors over one static group: `IsInitialized` (`0x4889e0`) tests a bit at `0xee1048`;
  `GetGraphicsResourceUserId` (`0x4889f0`) returns the `u64` at `0xee1058`; `GetUserSession` (`0x488a00`) returns the static session at `0xee1050`
  **only while that same `u64` is non-zero**. So the session's layout is fixed by the caller: mutex at `+0`, an id at `+4` that must be non-zero, the
  resource user at `+8`.
- Chat's demand on it is concrete: `nn::chat::gsv::Initialize` (`0x6c0810`) is a one-shot (atomic flag at `0xfe8348`) that locks **its own** object
  (`this+0x218`), then locks the gsv session and feeds `session+4` to a generator — and it `AbortImpl`s on any error, so a missing session is fatal
  rather than degrading.

The host therefore supplies a booted session instead of booting one: a small host-side stand-in answers the three accessors from a block holding a
zeroed mutex, `id = 1` and `resource_user = 1`. With it the null dereference is gone and the run fails in a well-formed way instead:

```
game called nn::diag abort: Result 0x20, call site sdk+0x6c085c     ; nn::chat::gsv::Initialize's own error path
```

So the stand-in is accepted past the lock and past the `+4` read, and what is rejected lies further in — either the meaning of that id or the next call
(`0x6c1e30`, entered from `0x6c1d64` after a second `GetUserSession`). Worth stating plainly: this is a stand-in for the graphics server, not the
server. NVN2 submits through gsv, so the real requirement stands — `BootWithRemoteMemory` taking a `MemoryRegion` is the shape of the thing that will
have to exist before the title draws.


Two things worth recording about the order of events, because they bound the work. The graphics stack is fully up *before* `chat:u` is contacted:
`vi` vsync at 60 Hz, the `nvn-mtl` window with `present tick 60 Hz` and the present-thread time-constraint policy, the 11,603-entry shader map with a
background prefetch, a run of texture uploads, 20 live address regions, and the guest's own `Prepare Thread` and `Presentation Thread`. So the renderer is
complete and idle when the run dies — but no frame has been presented, and the presentation thread is parked, not running.

There is also one latent defect this pass surfaced and did not chase: the Mac chain prints `Attribute offset 0x5C is not valid` across 2,838 of those
shaders. They translate and load, so it will show up as wrong geometry rather than as a crash, and it is the first thing to check when rendering starts.

### The syscall behind the abort: svc 0x21

The abort above is not the graphics server refusing something; it is a **syscall** the host answers with a placeholder. Following it out:

- `sdk+0x6c1c90` loads a value out of the gsv session (`+4`) and hands it to a bare `svc #0x21` trampoline (`0x1a4500`), then reads its result from
  `tpidrro_el0 + 8` rather than from the syscall's return.
- That word is why the abort read `Result 0x20`: the SDK writes `0x20` into the thread-local region (`0x6c1ea4`) and later treats it as the outcome.
  Reading an abort code without following which register produced it is how a status word gets mistaken for a message.
- `0x21` is `SendSyncRequest`. The SDK's own wrapper settles it: `nn::sf::hipc::SendSyncRequest(handle, msg, size)` compares `msg` against
  `tpidrro_el0` and calls `0x21` when they match, `0x22` (with the buffer) when they do not. `hle_svc.c` implements
  `0x01–0x06, 0x1E, 0x26, 0x27, 0x29, 0x2C, 0x2D` — no `0x21` — so it fell through to `(placeholder returns success)`.

Wiring `0x21` into the service handler (with the gsv session's `+4` minted as a real host session) disproved the buffer assumption rather than fixing it:

```
[RED] sf: gsv:u: HIPC message type 1217 not served
[RED] svc 0x21 on handle 0xd0001 -> 0xe401
```

`1217` is `0x4c1`, chat's own tag word at `tls[0]`. So the thread-local region carries the thread's **state**, not an IPC message, and the SDK's
`msg == tpidrro_el0` comparison only says which syscall its API wrapper picks.

One region further settles it the same way. At the syscall, `tls[0..0x7f]` is the tag followed by zeros, and `tls+0x100` is 16 zeros, a single `'S'` at
`+0x110`, then zeros again — no `SFCI` request and no CMIF header anywhere the host could parse. `0x6c1c90` shows why: it writes a state tag
(`0x4c1`, and after the call `0x4c1 | 1<<32`) at `tls[0]`, passes the session's `+4` field to the syscall, and reads the outcome back from `tls[8]` —
the same slot whose `0x20` was mistaken for the abort's message. Two of the three slots are bookkeeping; the region itself is the kernel's message buffer,
which simply holds no message.

The `'S'` that looked like the discriminator is not one, and the search for its writer ends in this host rather than in the guest: `dm/host/thread.c`'s
`guest_thread_set_id` stores the 32-bit thread id at `tlr + 0x110`, and Mario Kart World's `Prepare Thread` is thread 83 — `0x53`, which is `'S'` by
coincidence. The region is the guest's own TLRegion (state tag at `[0]`, outcome at `[8]`) plus host bookkeeping at `+0x110` (thread id) and `+0x1f8`
(thread object).

### Where `svc 0x21` gets its message

Eglantine is an Atmosphère-lineage kernel, so this is answerable by reading it rather than probing: `SvcId::SendSyncRequest = 0x21`
(`src/core/hle/kernel/svc.h`), dispatched in `svc.cpp`, implemented in `svc/svc_ipc.cpp`. `SendSyncRequest(handle)` passes `message = 0, size = 0`, and
the kernel then substitutes the **thread's local region** as the message buffer — `CleanupServerHandles`, `ReceiveMessage` and `SendMessage` all do
`msg_ptr = GetPointer(tls)`, `buffer_size = MessageBufferSize` when no buffer is given. That is also why the SDK's wrapper compares `msg` against
`tpidrro_el0`: passing the TLS pointer is how a caller asks for the kernel's buffer.

So chat's call *does* name a buffer, and it is the thread-local region — which is why looking 0x100 past it found nothing. What is missing there is the
**message**: at the syscall the region holds chat's tag `0x4c1` and zeros, because the step that would build a request (`0x6c1a50`, which asks for a
readable handle and receives 0) has nothing to build one from. No gsv, no handle, no request — and the SDK then reads its own `0x20` status back as the
result and aborts.

One layout note from the same source: `k_process.cpp` writes the **thread handle** at `tls + 0x110`, the slot this host fills with an ordinal thread id.
Same slot, different content — worth remembering for anything that reads it back.

### A frame

Four faults stood between the frontier above and a presented frame. Each was named from the guest's own code, and only the first is a stand-in:

| | |
|---|---|
| `nn::camera::Initialize` aborts with `Result 0xe401` at `main+0xcded98` | the request comes from `main+0x1c6d430`, a 12-word `SFCI` message whose session handle the caller reads out of its client object at `+4` (`ldr w23, [x0, #4]`) — and that word is `1`, a handle the host never minted (`hle_sf.c` issues `0xd0000+`). Its origin is not in any log; the sf layer now answers such a handle as a session of its own (`svc:0x1`) instead of refusing it |
| gsv's session, used through `svc 0x21` | `GetUserSession` hands out a block whose `+4` the SDK passes to the syscall; as the integer `1` it named no session. It is minted as a host session now, so the same field serves both readers |
| `CRASH sig=11 addr=0 pc=0 lr=main+0x959ae8`, frame 106 | `main+0x959ae4` calls `nn::vi::SetLayerNextHdrAdjustableBezierMetadata` through a PLT stub whose GOT slot holds `0`: the import is undefined **and strong**, and the loader bound it to 0 without a word. A void stub answers it — the host has one layer and no display manager — and the loader now prints every strong import it binds to 0, because finding that null jump cost far more than the line costs to print |
| `[nvn-mtl] FATAL submit re-entered` | `submit_now` unlocked `g_sub_mu` and never locked it: the lock was dropped in `02e336f0` while the unlock stayed, so the title's render and prepare threads replayed into one command buffer. Holding it for the whole submission is the order the comment above that mutex already claimed is valid |

With those, the title presents:

| | |
|---|---|
| swap chain | `WindowInitialize swap chain 3 textures, interval 1, first 3840x2160 format 0x25` |
| window crop | `WindowCrop 0,0 2560x1440`, then `0,0 2048x1152` — the picture the title presents is smaller than the swap chain, and scaling it up is the **system's** job, which the host's present pass does (`present_viewport` letterboxes the crop onto the canvas) |
| frames | 300 presented before the host's own memory watchdog stopped the run: `resident 37382 MB, GPU allocated 38440 MB` against a 24 GB guard. Steady frames are 25–50 ms with 12 ms of GPU; 87 of the 300 were long, up to 11 s, all of them pipeline compiles for pairs the boot prebuild had not built |
| the picture | a full-frame, correctly exposed render — 10.7 k distinct colours in a 160×90 sample, mean luma 103 — not a clear colour or a partial blit |

The 300 frames above are this host's guard, not the title's limit. With `DM_MEM_CAP_GB=48` the same dump ran to **frame 1585 in 414 s** with no
watchdog message and no crash, and the footprint it holds is a working set rather than a leak:

| frames | resident | GPU allocated | residency set |
|---|---|---|---|
| 300 | 39,169 MB | 38,357 MB | 2659 |
| 600 | 39,483 MB | 38,553 MB | 3455 |
| 1200 | 40,139 MB | 38,884 MB | 4756 |
| 1500 | 40,485 MB | 38,977 MB | 4982 |

~40.5 GB with 8 GB of the cap left, but it does creep: 1.3 GB over 1,200 frames while the residency set grows by 2,300 objects, which is slow enough to be
worth a longer run before calling it steady. The frame-time floor there was 20.8 ms.

Two things this measurement corrects. A screenshot taken without `DM_NVN_SHOT_OUT` saves the **raw swap chain**, where the 2048×1152 crop sits in the top-left corner of a black 3840×2160 frame; that is what the present pass is for, and reading it as the presented picture would have sent the next hour into the wrong subsystem. And the remaining `[RED] failed to create compute pipeline: Threadgroup memory size (49152) exceeds the maximum threadgroup memory allowed (32768)` is a real ceiling rather than noise: Apple GPUs cap threadgroup memory at 32 KB, and some of this title's compute passes ask for 48 KB. Those passes are what stands between "a frame" and "a correct frame". The 24 GB guard is a default for hosts where runaway memory once panicked the machine, and on
this 64 GB Mac it was silently bounding a title that needs about 40 GB -- the wall read as a rendering failure at frame 300.

### Where the 40 GB goes

The footprint above is this host's, not the title's: the guest maps **0.98 GB** of address regions while Metal holds **37.4 GB**. `DM_NVN_ALLOCPROF=1` was extended to
answer the second half of that question -- a census of the residency set plus the guest's own description of any very large texture:

```
residency census: resident set 33.4 GB of 37.4 GB -- 1598 textures 30.1 GB, 1105 buffers 3.3 GB, 0 other 0.0 GB;
  largest textures: 8192x8192x1 fmt 151 x68 mips12 s1 (5803 MB), ... (5803 MB), ... (5803 MB)
big texture: guest 8192x8192x68 levels 12 target 4 fmt 0x8e → Metal 8192x8192x1 mips 12 array 68 fmt 194 1451 MB (ser 31607) standalone
```

Two textures of that shape, and both are the title's own:

| guest format | Metal | size |
|---|---|---|
| `0x8E` ASTC 8x8 sRGB | `ASTC_8x8_sRGB` | **1451 MB** |
| `0x4F` BC6H | `BC6H_RGBUfloat` | **5803 MB** |

The second is 4x the first because BC6H is a byte per texel where ASTC 8x8 is a quarter of one -- that is the guest's own format, not a rewrite of it, and the first reading of these
numbers (an upload path densifying an ASTC texture) was wrong. What was actually wrong is **how many copies of it the host kept**: a streamed texture is re-uploaded into a new
Metal texture and the one it replaced is kept as a *spare* so a submission still reading the old content does not wait -- so the array, its spare and the copy still retiring were
three of it, 17.4 GB of a 33.4 GB resident set. Past 512 MB the replaced texture is retired on its fence instead, which took the frame-300 footprint from **37.1 GB to 30.9 GB**
with no crash and no change to the picture.

Two costs remain, both visible in the same log:

How much of it is even there settled the next step. `nvn_sparse_copy` already returned the bytes it could not map; logging that number (`36f3ea7c`) says:

| array | storage | unmapped | mapped |
|---|---|---|---|
| BC6H 8192x8192x68 | 5805 MB | 5292 MB | **9%** |
| ASTC 8x8 sRGB, two of them | 1453 MB each | 1323 / 1407 MB | **2-9%** |

So a dense upload gathered and uploaded about five times the content the title had, and the gather itself -- `malloc` plus a zero-filling copy -- dirtied every byte of it:
5.3 GB of zeros written per upload. The buffer now comes from a fresh anonymous mapping, which reads 0 without committing anything, and unmapped runs are left alone
(`nvn_sparse_copy_zeroed`, `81e2bc61`):

| frame 300 | before | after |
|---|---|---|
| resident | 30,907 MB | 28,829 MB |
| GPU allocated | 29,654 MB | 29,552 MB |
| rate | 3,296 frames in 178 s | 6,356 frames in 166 s |

The zeros were memory traffic as well as memory, which is why the run nearly doubled. What remains is one full-size Metal staging buffer per upload (line 2436, 5.8 GB while an
upload of that array runs) and the dense materialisation itself: the array is **sparse** on the console, only mapped pages are paid for, and a dense 5.8 GB texture for a 9% mapping
is the difference between this host's ~29 GB and the console's budget. Metal's own answer to that is sparse heaps, not a smaller format.

### Native sparse textures: Mario Kart World's probe corrected, its game integration experimental

The original probe for Mario Kart World's arrays used `newTextureWithDescriptor:offset:` on an `MTLHeapTypeSparse` heap. That overload is for placement
heaps; its failure did not establish that sparse textures were unavailable. The corrected `nxnative/dm/tools/mtl_sparse_probe.m` uses
`newTextureWithDescriptor:` and an explicit 64 KB sparse page size. On the M4 Max with macOS 27.0.1 it creates genuinely sparse arrays of Mario Kart
World's own shapes, 8192×8192×68 ASTC and BC6H. Their tile geometry matches the guest's 64 KB tiles (512×512 texels for ASTC 8×8, 256×256 for BC6H).
Sparse resources use their mappings for residency and cannot be added to a Metal residency set.

Mario Kart World's opt-in `DM_NVN_NATIVE_SPARSE=1` upload prototype keeps block compression and gathers only mapped tiles. Its direct Metal 4 GPU tests
pass 112 checks for coloured mapped tiles, holes, partially mapped ASTC tiles, mip tails, remapping, both GOB layouts and the full 68-layer BC6H shape.
The first full-game Mario Kart World run reduced the early footprint to about 12–13 GiB but encountered a GPU address page fault around frame 206. This
is not a validated gameplay improvement: the experiment stays off by default, and the restored POC uses the dense path. Bindless use, sampling, copies,
views and lifetime differences from the direct-read test still need to be isolated. The
[game note](../nxnative/dm/games/0400C3F00006E000/README.md) tracks the current result.

### The 48 KB compute kernels are one threadgroup each

The compute pipelines Apple refuses are uniform: of Mario Kart World's 729 compute kernels, 251 declare threadgroup arrays and **168 declare exactly 49152 B** --
`threadgroup spvUnsafeArray<uint, 12288> _37;`, the array SPIRV-Cross emits for a workgroup buffer. Apple's limit is 32768 B, so they never create, and every dispatch of them
is retried (12,309 attempts in one 130 s run). None of the 168 touches `.elements`, and the indices are data-dependent (`_37[int(_676)]`), so the array cannot be shrunk on
inspection.

What makes this fixable rather than a project is the dispatch shape: with the refusal path naming its program and grid (`a92` above), **every one of them is grid 1x1x1** --
one threadgroup per dispatch. So the array can be spilled to an ordinary device buffer with no per-group indexing at all: a 48 KB scratch buffer per dispatch, bound as an
extra buffer argument, with `threadgroup spvUnsafeArray<T, N> x;` rewritten to `device spvUnsafeArray<T, N>* x [[buffer(K)]]` (the type is kept, so `x[i]` still means what it
meant). A dispatch in flight could overlap the next, so the host wants a small ring of these buffers rather than one.

That is the next piece of work: the rewrite in `dm/gfx/tools/dmsh_build.py`, the binding and ring in `nvn_mtl.m`'s dispatch path, and the 168 kernels as the test.

The rewrite was compiled before any of it was built into the tool. On one of the 168 (`7caf175d0e2ada58_b.metal`, kernel `main0`), in `.gamedump/MarioKartWorld/spike/`, the
declaration `threadgroup spvUnsafeArray<uint, 12288> _37;` is dropped and the kernel gains one parameter:

```metal
kernel void main0(constant spvDescriptorSetBuffer0& spvDescriptorSet0 [[buffer(0)]], uint3 gl_WorkGroupID [[threadgroup_position_in_grid]],
                  uint3 gl_LocalInvocationID [[thread_position_in_threadgroup]],
                  device spvUnsafeArray<uint, 12288>& _37 [[buffer(30)]])
```

`xcrun metal -std=metal3.0 -c` accepts it (10,464 bytes of air against the original's 10,240, and no threadgroup memory left), and two shapes that look natural do **not** work:

- a **pointer** (`device spvUnsafeArray<...>* _37`) fails at the first store -- `_37[i]` becomes pointer arithmetic on whole arrays, and the prelude's assignment operator is address-space qualified;
- index **31** is refused by the compiler itself: a kernel's `[[buffer(n)]]` must be 0..30 here, and only 0 is in use (the argument buffer), so 30 is free.

That is the shape to build into `dmsh_build.py`: rewrite the declaration to that reference parameter, record the byte count in the shader's metadata, bind a ring of 48 KB buffers
at argument-table index 30 in the dispatch path, and take the 168 kernels as the acceptance test. Changing the translator changes the chain version, so this costs one full
retranslation of the 11,603 shaders and a new `b-<chain>` directory.

Built and run: **zero refusals**.

| | before | after |
|---|---|---|
| `failed to create compute pipeline` | 12,309 in 130 s | **0** |
| shaders in the library | 11,577 | 11,577 (168 with `tg_spill`) |
| shader load misses | 95 | 93 |
| frames | 6,356 in 166 s | 2,853 in 156 s |

The retranslation needed the game's own carriers, which had to be rebuilt first: `shader_split.py <romfs> <exefs/main> <package> ...` over Mario Kart World's dump
produced 11,603 shaders (729 compute, matching the census) and 14 carrier files in `.gamedump/MarioKartWorld/shader/`, which is the directory `dmsh_build.py` wants as its
package argument. With it the chain `e768d85cea2b` built completely -- 11,577 metallibs, the same count as before -- and 168 of the reflection files carry `tg_spill`,
exactly the kernels that used to be refused.

The superseded chain `b-5f4fb6fce881` (1.5 GB) was deleted once the new one was verified, as its cache is keyed by a version nothing looks for any more.

### What the 0x5C warning is not

`translator 2838 in 2838 shaders Attribute offset 0x5C is not valid.` is Metal's own warning text, counted by the build like the threadgroup one. The obvious reading --
that NVN attribute *byte offsets* are being used as Metal attribute *indices*, and 92 is out of range -- is **wrong**: the generated MSL uses `[[attribute(0)]]` through
`[[attribute(8)]]` and nothing above 31 anywhere in the 11,577 shaders.

So the offset Metal is rejecting belongs to a *byte* layout, which points at the vertex layout the host builds for a draw (a stride/offset beyond the buffer), not at the
translated shader. That matters because it is the leading suspect for the picture: models black, sky pieces missing, with only 93 shader-load misses in the log -- a silent
defect, exactly what bad vertex offsets look like.

Next probe: take a draw whose shader warns, log the vertex layout the host constructs for it beside the guest's own attribute table (offset, stride, format), and compare.

Follow-up attempts, all negative, narrowing where the warning can come from:

| tried | result |
|---|---|
| attribute indices above 31 in the MSL | none -- the library uses `[[attribute(0)]]`..`[[attribute(8)]]` |
| `xcrun metal -std=metal3.0 -c` on 400 shaders | no warning |
| `xcrun metal -c -O1 -fpreserve-invariance` (the build's own flags) on 120 vertex shaders | no warning |
| `metal -c` then `metallib` on 60 vertex shaders | no warning |
| the phrase in any file of the tree, including the vendored spirv-cross and its binary | only in `dist/`'s copy of vendored Ryujinx sources, never in live code |

So the text is neither ours nor reproduced by the toolchain on an arbitrary shader: it comes from the build path itself, for a subset of shaders the alphabetical sample missed. The next
attempt should not guess a subset -- run `dmsh_build.py` with a single shader key (`<package> <cache> <key>`) for a shader that warns, and capture the exact tool invocation and its
stderr. The build already knows which keys they are; the summary only prints the count.

Located. The text is Ryujinx's, not Metal's -- `third_party/ryujinx/src/Ryujinx.Graphics.Shader/Instructions/AttributeMap.cs`:

```csharp
if (!(isPerPatch ? _attributesPerPatch : _attributes).TryGetValue(offset, out AttributeEntry entry))
{
    context.TranslatorContext.GpuAccessor.Log($"Attribute offset 0x{offset:X} is not valid.");
    return Const(0);          // the load becomes a literal zero
}
```

So in 2,838 shaders the machine code loads a vertex attribute at byte offset **0x5C that the translator's attribute map has no entry for**, and gets 0 back with no
error. That is the shape of the picture: a component read as zero rather than a draw failing, so nothing reports it.

`tools/shader_notes.py` now lists the keys behind a note (read from the built reflections, so it never costs a retranslation):

```
11577 shaders in .../b-e768d85cea2b
  2838  Attribute offset 0x5C is not valid.
        keys: 0058e86e0e243199_b 007fd1f61fa16b45_b ...
```

The first of them, `0058e86e0e243199_b`, is a **vertex** shader whose recorded inputs are locations 1, 2, 3 and 5 -- so the map it was built from is sparse, and the
question is now narrow: why its attribute table omits 0x5C when the code reads it. Compare that shader's declared table (the SPH attribute list the translator reads)
against the offsets its code loads.

**Closed: the guest does not bind it either.** With `DM_VATTR_LOG=1` (the probe above) the run logs the attributes the guest declares for each draw -- offset and format for all
16 slots, once per vertex program:

```
vs d241dbb5bea37a6d n=16 offs 0/41 c/17 0/0 0/0 0/0 0/0 0/0 0/0 0/0 0/0 0/0 0/0 0/0 0/0 0/0 0/0
```

64 vertex programs were sampled, typically with one or two live attributes (offset 0 format 41, offset 0xC) and the rest `fmt 0` = unbound. **No table contains 0x5C**, and
21 of the 64 sampled programs are among the 2,838 that carry the note -- so the shaders that read 0x5C are running draws in which the guest does not declare it.

So the translator's `Const(0)` is a legitimate value for an unbound attribute, not a dropped one: the warning is benign, and the black picture has another cause. The lead is
closed; the note stays in the build log as a known-benign line rather than a suspect.

The streams close it twice over. Model draws (filtered to three or more live attributes, or a stride of 0x20 up) show:

```
vs 7a1585ef822af63c n=10 offs 0/34 c/105 10/105 0/0 … 14/17 18/18 | streams 0:s28/d0
vs e4c4359e88ac765c n=15 offs 0/34 14/105 18/105 … 1c/17 20/17 … c/41 | streams 0:s36/d0
```

One stream each, stride **0x28 to 0x36**, with five to seven live attributes at 0, 0xC, 0x10, 0x14, 0x18, 0x1C, 0x20. So `0x5C` is **beyond every stride the guest uses** -- a read there
would fall into the next vertex -- which means those loads are in code these draws never take, and the zero is harmless. The lead is closed from both directions.

What the same lines show for the picture: MKW's model vertices are a single interleaved stream of 40--54 bytes, and two of the attributes carry format **105**, which the NVN format table
(`nvn_fmt_mtl.c`) reads as `RGB10A2Uint`. Packed integer normal/tangent data would be plausible; the `Uint` reading of a model attribute is not. Since Switch 2 has its own format
numbering, that table is now the thing to check: a misread format gives the right offsets and the wrong component types, which is exactly black geometry with no error.

The format table reads the observed numbers like this (`nvn_fmt_mtl.c`; the host logs them in decimal):

| logged | NVN | table | meaning |
|---|---|---|---|
| 41 | 0x29 | `RGBA16Float` | position: four half floats, 8 B |
| 17 | 0x11 | `RG16Float` | two half floats, 4 B |
| 18 | 0x12 | `RG16Unorm` | two unorms, 4 B |
| 37 | 0x25 | `RGBA8Unorm` | colour, 4 B |
| **105** | **0x69** | **`N` -- no counterpart** | 10:10:10:2 **Snorm**, 4 B: a packed normal or tangent |

So a model vertex in these draws is: half-float position at 0, a packed 10:10:10:2 signed-normalised pair at 0xC and 0x10, a two-component float and a two-component unorm
at 0x14/0x18, and a colour at 0x1C -- a normal layout whose only unsupported member is the one that carries **normals and tangents**.

That is the shape of the picture: positions decode (RGBA16Float, supported), so geometry sits where it should, while the two attributes that carry the lighting frame arrive through a
format the table maps to nothing. A surface with a dead normal reads as black however correct the geometry is -- and no log line says so, because it is a format substitution, not a
refusal.

`vattr_bytes` already knows the size (4 bytes for 0x69), so the missing piece is the *type* the shader is handed. Because the host builds the vertex buffer per draw, it can unpack
10:10:10:2 Snorm to RGBA16Float there, with no translation-chain change at all -- unlike a fix at build time, which would need draw state the offline build does not have.

### The normals were packed, and that was the black

MKW's model vertices carry normals and tangents as **10:10:10:2 signed** (NVN `0x69`, `0x6A`) at offsets 0xC and 0x10 of the interleaved stream. `nvn_fmt_mtl.c` maps that
group's signed members to `N`, and Metal has no vertex format for them either, so the attribute reached the shader through a format that does not describe it: positions
(`RGBA16Float`, `0x29`) decoded correctly while the lighting frame did not, which is black geometry with nothing in the log.

The host already converts vertex data on the CPU for the formats Metal cannot express (`vconv_wanted` -> `vconv_fill` -> a `Float4` attribute), so `0x69`/`0x6A` now join that path:
each 10-bit signed component unpacked to a float, divided by 511 and clamped for the normalised variant, alpha `1`.

The result, by eye: **the title screen now comes up completely, and lit particles drift across it from right to left.** Before this the picture was black apart from unlit shapes.
The 3D world behind the title still does not draw -- a separate question, and the next one.

### Every vertex format the title uses, and none of them is missing

Widening the probe to any first-seen vertex program (353 of them) gives 19 distinct attribute formats. Read against `nvn_fmt_mtl.c`, and against `vfmt()` in `nvn_mtl.m`
(the *vertex* mapping, which differs from the texture one):

| fmt | NVN | table (texture) | `vfmt()` (vertex) | uses |
|---|---|---|---|---|
| 46 | 0x2E | `RGB32Float` gate: `Float4` | `Float4` | 581 |
| 105 | 0x69 | **`N`** | `Int1010102Normalized`, and now CPU-unpacked | 510 |
| 17 / 18 | 0x11 / 0x12 | `RG16Float` / `RG16Unorm` | `Half2` / `UShort2Normalized` | 471 |
| 37 | 0x25 | `RGBA8Unorm` | `UChar4Normalized` | 341 |
| **34** | **0x22** | **`N`** (no RGB32 *texture*) | **`Float3`** | 232 |
| 13, 39, 1, 22, 38, 19, 5, 15, 42, 3, 10, 45 | | all supported | all supported | 585 |

So the two `N` entries the texture table shows are both fine as **vertex** attributes: `0x22` is a three-float position and maps to `Float3`; `0x69` maps to
`Int1010102Normalized` and is unpacked on the CPU. **The format list is not what keeps the 3D world off the screen** -- every format the title binds has a vertex path.

That leaves the world pass's own state: depth (a world draw failing a depth test against an uncleared or wrong-formatted target), culling, or the transforms it is given.

### The world pass exists, with depth, and then goes nowhere

`DM_NVN_GPUPROF=every:900` profiles a whole attract frame instead of frame 1. Frame 1800 has **126 render passes, 21 of them with a depth attachment** -- and the
world is unmistakably in there:

| pass | size | colours | depth | draws | what it looks like |
|---|---|---|---|---|---|
| 191835 | 2048x1152 | 1 (fmt 92) | 1 (fmt 260) | **586** | the world's main pass |
| 191813 | 2048x1152 | 1 | 1 | 585 | its twin (or a second view) |
| 191812, 191834 | 2048x1152 | 1 | 1 | 310 | shadow-caster or depth-only work |
| 191809-191811 | **3072x3072** | **0** | 1 (fmt 250) | 74-78 | **shadow maps**, depth only |
| 191820 | 1024x576 | 1 (fmt 115) | 1 | 75 | a lit sub-pass (fmt 115 is RGBA16F) |

So depth is attached, cleared or loaded, and six hundred draws go through it: the world is **drawn**, not skipped. Frame 1 by contrast has five passes and no depth at all -- which is
why profiling frame 1 said "no world pass" and was misleading.

That moves the question from "why is the world not drawn" to **"where does the 2048x1152 colour target go"**: either the composite that should sample it does not, or it samples
the wrong texture/serial. `DM_NVN_PASSDUMP` prints attachments and reads by serial, which is the tool for that -- follow serial of pass 191835's colour target to the pass that draws
the window.

### The dataflow is intact: the window samples the world

`DM_NVN_PASSDUMP=every:900` records a whole attract frame with attachments and binds by serial (F450, 40,653 lines). Following the world's colour target forward:

```
P 33816 c0 ser=31737 fmt=92 2048x1152 clear          the world's first pass writes serial 31737
T 33924 bind st? slot? ser=31737                      the final pass binds it
P 33924 c0 ser=2 fmt=71 3840x2160 load                and that pass is the 3840x2160 window composite
```

So the chain is complete -- world pass 33816 writes 31737, the window pass 33924 binds 31737 and is the only pass that does, and 33924 is the last pass of the frame. **Nothing is dropped between producing the
world and compositing it**, which rules out the "the composite never samples it" hypothesis.

What is left is either the target's content or the composite's draw: if serial 31737 is black, the world's 586 draws wrote nothing (depth test rejecting
everything, a degenerate viewport, or colour writes masked); if 31737 holds the world, the composite samples it wrongly (UVs, level, blend).
`DM_CTL texraw 31737 <path>` (or a `texdump` of the frame) answers that in one run and decides between the two.

One operational note for that dump: **serials are assigned per run**, so they cannot be carried between processes -- `31737` in one run is `31753` in the next, and a `texraw` for a
serial read from an earlier log answers `[texraw] ser=31737: no host texture`. The passdump and the `texraw` must therefore happen in the *same* process: start the host with
`DM_CTL` and `DM_NVN_PASSDUMP=every:900`, read the world pass's serial from that run's log once the dump frame has gone by, then append `texraw <serial> <path>` to the control file.
A host launched with a trailing `&` inside a shell call is killed when that call returns, which is how the first attempt lost its window.

### The world's colour target is black

The dump, in the process that printed the serial (this run's was `31747`, and serials differ per run):

```
[texraw] ser=31747 2048x1152 format 92 type 2 -> shots/world.raw
37748736 bytes for 2359296 texels = 16 bytes per texel
RGBA32F interpretation: 5 non-zero values in a 200,000-value sample, max 0.0
```

So the 2048x1152 target the window composites is **essentially all zeros**. The composite is innocent: it samples the right serial, and what it samples is black.

That places the fault inside the world pass itself -- pass 33994 in that frame, 2048x1152 against a Depth32FloatS8 target with 586 draws. The draws are recorded and
replayed, and they leave nothing in the colour attachment. The remaining candidates, all inside that pass:

- the depth test rejecting every fragment (clear value and compare function -- an inverted comparison against a cleared buffer rejects everything);
- a viewport or scissor that does not cover the target (or is degenerate) for those draws;
- the colour write mask cleared for them.

A passdump already prints the pass's attachments; what it does not print is the per-draw depth state, viewport and mask, which is the next probe: log those for the first
draw of pass 33994 and compare against what a 2048x1152 world pass should have.

### The per-draw state is right, and the dump was of the wrong target

`DM_VDRAW_LOG=1` prints the first draw of every pass that has a depth attachment: both formats, the depth test / write / compare, the colour write mask, the viewport and the
scissor. Across a run the 2048x1152 colour passes read:

| count | target | depth state | mask |
|---|---|---|---|
| 5305 | 2048x1152 fmt 63 | dt1 dw0 df3 | `0xffffffff` |
| 2427 | 2048x1152 fmt 63 | dt1 dw0 df4 | `0xffffffff` |
| 1229 | 2048x1152 fmt 63 | dt1 dw1 df4 | `0xffffffff` |
| 2025 | 2048x1152 fmt 63 | dt1 dw0 df2 | `0xffffffff` |
| 74 | 2048x1152 fmt 63 | dt1 dw1 df2 | **`0`** -- a depth prepass, correctly masked |

Viewport and scissor are full-target in every one of them. So **the mask, viewport and scissor are not the fault**, and the depth state varies as a real renderer's would.

It also corrects the previous reading: the target I dumped with `texraw` was **fmt 92**, while these world-colour passes are **fmt 63** -- two different textures of the same
size, and the passdump lists 43 writers of 2048x1152. The black dump was therefore qne of an unknown 2048x1152 texture, not established as the world's own. Re-dumping with
the serial of a fmt-63 world pass is the next step, and only then is "the world's colour target is black" a fact rather than a guess.

### NVN fmt 63 is Metal fmt 92: the dump was the world's target after all

The two probes print different enums -- `DM_NVN_PASSDUMP` prints the Metal pixel format, `DM_VDRAW_LOG` prints the NVN one -- and matching them by pass number in a single
process settles it:

```
pass 32186: 2048x1152  NVN fmt 63  == Metal fmt 92  serial 48215
pass 32191:  512x288   NVN fmt 41  == Metal fmt 30   serial 34530
pass 32192: 1024x576   NVN fmt 41  == Metal fmt 115  serial 34542
```

So `fmt 92` in the passdump **is** `fmt 63` in the draw log: the target dumped with `texraw` was the world's own colour target, and "the world's colour target is black" stands.
The correction that said otherwise compared a Metal number against an NVN number and is itself the error worth remembering.

That leaves a tighter question than before: the per-draw state is right (full mask, full viewport and scissor, a real depth state) and the target still ends up empty. Two host-side
mechanisms can do that without any log line -- the **store lookahead** deciding the attachment need not be written back, and **draw skipping** (`zskip`) deciding a draw's output is
already covered. Both are the host's own optimisations rather than anything the guest asked for, which is where to look next: the world pass's draws are recorded, its state is
correct, and nothing it produces reaches the target.

### The store lookahead writes back everything

`DM_VSTORE_LOG=1` prints the lookahead's verdict per attachment. Across 4,000 verdicts **every one is `state 1 why 6`**, and `why 6` is the fallback the code applies when the
pass ended outside the index (`Pass ended outside the list / index unavailable: always write back`):

| count | verdict |
|---|---|
| 2364 | depth0 state1 why6 load1 wrote1 |
| 1094 | depth0 state1 why6 load0 wrote1 |
| 426 | depth1 state1 why6 load1 wrote1 |
| the rest | depth1/depth2, always `why 6` |

So for this title the lookahead decides nothing and writes everything back: **it cannot be what empties the world's colour target**, and its `why 6` also says the index is not
available for these passes, which is worth knowing on its own (the optimisation is inert, not harmful).

With the mask, viewport, scissor, depth state, dataflow and now the store verdict all clean, what is left in the host is **draw skipping** (the zero-source skip deciding a draw's
output is already covered). If that is not it either, the world's draws are running and their geometry collapses -- a transform read from the wrong uniform slot puts every vertex
at one point, which also leaves a target untouched with no error anywhere.

### Draw skipping is not it either: the world target stays black with it off

`DM_NVN_ZSKIP=0` disables the zero-source skip, and the world's target is unchanged: 5 non-zero floats in a 200,000-value sample, max 0.0, and the frame's mean luma 11.4 (a
transition, so darker than a settled frame). So neither host-side optimisation drops the pass's output.

**Everything about the pass is now verified correct and it still writes nothing:** an attached depth target, 586 recorded draws, a full colour mask, full-target viewport and scissor,
a plausible depth state, the store lookahead writing back, skipping disabled, and a window pass that binds the result. The world's draws are replayed and no fragment reaches the target.

That leaves the draws' own geometry: if the vertex stage's transforms come from the wrong place -- a uniform slot read at the wrong offset, the usual way for a port to put every
vertex of every model at one point -- the pass rasterises nothing, stores zeros and logs nothing. The next probe is therefore on the vertex side of one world draw: the clip-space
position the vertex shader produces for its first vertex, beside the transform it should have used. `DM_NVN_UBP`-style buffer dumps or a `peek` of the constant buffer at the draw's
uniform slot would give that without a rebuild.

### The vertex uniform block, first attempt

The probe now prints the largest vertex-stage uniform block with its first sixteen floats. The world pass answers:

```
vdraw:   vubo slot 6 addr 0x8882033a00 size 43456: 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0
```

43,456 bytes and the first 64 bytes zero. That is probably **not** the transform: the biggest block is a data block, and a 43 KB slot starting with zeros is what a resident buffer
looks like rather than a constant block. So this answers nothing yet -- the probe picks the largest slot, and it should name slots 0-3 (NVN's `c0` is where a title's per-draw constants
live) and print each one's first four rows, which is how a model-view-projection matrix reads.

Recorded so the next run does not repeat "biggest block" as if it were the transform.

## Where this leaves the port (2026-11-06)

### What runs now

The native Mac host boots Mario Kart World through `nnMain`, plays the attract loop and draws a picture a person recognises:

| | |
|---|---|
| title screen | **complete, lit** -- packed normals unpacked on the host (`32bdfda7`), with lit particles drifting across |
| compute | **0** refused pipelines, from 12,309 retries per run: the 168 kernels declaring 48 KB of threadgroup memory spill to a device buffer (`e768d85cea2b`, `ee6d6bf9`) |
| stability | **176,820 frames in 3,001 s** (~59 fps) with zero crashes or aborts |
| footprint | **28.8 GB** at frame 300, from 37.1: spare copies retired (`6f470f7e`) and the sparse gather stopped zero-filling (`81e2bc61`) |
| shaders | 11,577 of 11,603 build and load; 93 distinct misses per run |
| vertex formats | 19 distinct formats across 353 programs, **every one has a vertex path** (`8d1513f0`) |

### The one open item

**The 3D world behind the title does not appear.** Everything measurable about the pass that should draw it is correct and its colour target still stores zeros:

| verified | how |
|---|---|
| the pass exists and draws | 2048x1152, depth attached, **586 draws** (`DM_NVN_GPUPROF=every:900`) |
| colour write mask | full `0xffffffff` on every world colour draw (`DM_VDRAW_LOG`) |
| viewport and scissor | full target on every one of them |
| depth state | varies as a real renderer's does (dt1 dw0 df3/df4/df2, dt1 dw1 df4/df2) |
| dataflow | the window pass binds the world's own serial (`554c3f1c`) |
| the target's content | **black** -- 5 non-zero floats in a 200,000-value sample (`00d2a00a`, format resolved in `e412b175`) |
| the store lookahead | inert: all 4,000 verdicts are `state 1 why 6` = always write back |
| draw skipping | `DM_NVN_ZSKIP=0` changes nothing (`2c9c3fac`) |

So the fault is in **what the draws are given**, not in how the pass is rendered. The remaining suspect is the vertex stage's transforms.

### The slots 0-3 probe: the zeros are an unsampled window, not a broken binding

The `vdraw` line now prints vertex uniform blocks 0-3, each with its first four rows. On the world pass's first draw -- pass 1322, 2048x1152, `chmask 0xffffffff`, depth attached -- **every slot 0-3 reads zero or denormal**:

```
vdraw: pass 1322 target 2048x1152 fmt 63 | depth 2048x1152 fmt 53 | ds dt1 dw0 df3 st0 | chmask 0xffffffff | vp 0,0 2048x1152 | sc on 0,0 2048x1152
vdraw:   vubo slot 0 addr 0x88d5197700 size 768: 0 0 0 0 | 0 0 0 0 | 0 0 0 0 | 0 0 0 0
vdraw:   vubo slot 1 addr 0x884bfde600 size 2432: 0 0 0 0 | 0 0 0 0 | 1.607e-40 0 0 0 | 0 0 0 0
vdraw:   vubo slot 2 addr 0x8793cc7000 size 256: 0 0 0 0 | 0 0 0 0 | 0 0 0 0 | 0 0 0 0
vdraw:   vubo slot 3 addr 0x8793cc7000 size 256: 0 0 0 0 | 0 0 0 0 | 0 0 0 0 | 0 0 0 0
```

An earlier draft of this section called that "the garbage branch: the vertex uniform binding is the bug". **The guest's own bind log contradicts that**, and the correction matters more than the original reading.

`DM_NVN_UBO_LOG=1` (added in `hle_nvn.c`'s `nvnCommandBufferBindUniformBuffer`) prints what the guest actually asks to bind. Over its first 400 binds the **vertex stage binds slot 0 41 times** at `0x831b85a000` size 65536 and **4 times** at `0x83078c7000` size 256. So slot 0 is not unbound -- the guest binds it repeatedly.

The address the draw actually held, `0x88d5197700` size 768, **appears nowhere in the bind log**. The log is capped at the first 400 binds of the run and pass 1322's draw falls after that cap. The zeros are therefore what the replay held for a pass the sample never reached, not evidence that the binding never happens. The draw-time histogram makes the same point from the other side: slot 0 reads `0x8448d97700` size 768 in 561 passes and `0x8448e14700` size 576 in 748 -- several distinct addresses, all past the cap.

Two things this leaves standing, and one it clears:

- **cleared:** "the guest never binds slot 0" is false, so nothing yet shows the binding is dropped or mis-indexed;
- **standing:** the 768-byte slot 0 is the right size for a constant block (768 B = 192 floats = 48 vec4 rows, far more than an MVP needs), so that address is the one worth reading;
- **standing:** the draw-time zeros still have to be explained -- they are now an unread block rather than a misread one.

### The cap raise answered the binding question: the binding is correct

`DM_NVN_UBO_LOG` now takes its cap from the switch's own value (`1` keeps the 400-line sample, a larger number is the cap), so `DM_NVN_UBO_LOG=1000000` logs the whole run: **665,747 binds**.

With the cap gone, the draw's address **is in the log, in the same file**. Pass 1323's `vdraw` line reads `vubo slot 0 addr 0x87af197700 size 768`, and the same log carries `ubo bind: st 0 slot 0 addr 0x87af197700 size 768` **109 times**. Addresses are per-run, but these two lines come from one run, so the match is exact: the replay holds precisely what the guest bound. **The binding is not the bug.** The earlier "garbage branch" reading was an artefact of the 400-line cap, and raising it settles the question the cap was blocking.

Three further facts came out of the wider probe:

- **The vertex stage binds slots 0-13, not 0-3.** Slot 0 is bound 13,161 times; the *hottest* bindings are **slot 4 at 256 B (82,471 binds)** and **slot 12 at 384 B (80,577)**. The original probe read only slots 0-3, so it never looked at the busiest two.
- **Slot 0 is not a matrix and not zeros.** For the world pass's first draw it is 48 rows with 121 real-number floats, and the pattern **repeats every 10 rows** -- row 1's third field differs between copies (`-4.16e+34`, `5.92e+20`, `-1.55e+26`), so it is an array of per-object records, not a transform. The "all zeros" in the earlier four-row print was a 64-byte window into that array.
- **Most slots are zero for that draw**, including slot 4 -- the most-bound slot in the whole run. Slots 2, 3, 5, 7, 9 and 13 all alias one 256-byte address (`0x8915cc7000`), a shared zero bank.

### The colour target IS all zeros -- verified in-process, and an earlier "not all zeros" correction is withdrawn

The depth-target read was run to separate "nothing rasterised" from "rasterised but colour masked". It settled the first question and, on the way, retracted a claim this doc made an hour earlier.

The `vdraw` line now prints both targets' serials, so a `DM_CTL` `texraw` can name them without guessing:

```
vdraw: pass 1318 target 2048x1152 fmt 63 ser 34470 | depth 2048x1152 fmt 53 ser 34469 | ds dt1 dw0 df3 st0 | chmask 0xffffffff ...
```

Six depth dumps and two colour dumps were issued against the serials printed **by the same run**, spread over ~12 s (about 600 frames at 20 ms), and every one reads back clear:

| sample | target | result |
|---|---|---|
| `d_1.raw` .. `d_6.raw` | depth 2048x1152 fmt 260, ser 34563 | **0 / 589,824 texels differ from 1.0** -- the whole buffer is the clear value |
| `c_1.raw`, `c_2.raw` | colour 2048x1152 fmt 92, ser 34564 | **0 / 589,824 texels nonzero** |

**Depth cannot answer "did geometry rasterise" in this pass.** The state is `dt1 dw0` -- depth test on, **depth write off** -- so a rasterised fragment leaves the depth buffer at clear by design. The depth read is therefore inconclusive for the geometry question and should not be quoted as evidence either way. That leaves colour as the only witness: with `chmask 0xffffffff` and a full viewport and scissor, a rasterised fragment would have written colour, and none did.

**The "not all zeros" correction is withdrawn.** An earlier revision here reported 2.70 % non-black pixels in `world.raw` and treated "dumps all zeros" as wrong. But `world.raw` came from serial **31747**, which appears in **no log as a target** -- so it was never confirmed to be the world's colour target at all, and its content belongs to some other texture. Read with the run's own verified serials the world's colour target is empty in 8 of 8 samples. The original "dumps all zeros" reading stands.

One layout fact from that episode does hold and is worth keeping: a `texraw` row is `w * 16` bytes but the blit packs texels at their native **4 bytes**, so texel *x* of row *y* is at `y * 32768 + x * 4`; the remaining 24,576 bytes of each row are padding and **100 % zero** (verified). Reading at a 16-byte texel stride samples three quarters padding.

### The draws submit real vertex counts, and the world renders as a depth prepass plus a colour pass

`DM_NVN_PASSDUMP=every:60` (one dumped frame per second) produced 724 `D` lines in 45 s. Its `D <pass> prim=… vc=… inst=… blend=… wm=… dt=… dw=…` line records the first draw of each pass, so `vc` and `prim` answer the vertex-count question without a rebuild. Filtered to the world's 2048x1152 target there are **100 sampled draws across 10 frames** (F30…F570):

| colour mask | depth write | draws |
|---|---|---|
| `wm=0xffffffff` | `dw=0` | 54 |
| `wm=0xffffffff` | `dw=1` | 25 |
| `wm=0` | `dw=1` | 7 |
| `wm=0xfffffff3` | `dw=0` | 7 |
| `wm=0x7f` | `dw=0` | 7 |

**31 of the 100 submit more than 100 vertices**, up to `vc=8340` with `prim=4` (triangle list). The world is drawn as a **pair per frame**: a depth prepass (`wm=0 dw=1`, colour writes off) and then a colour pass (`wm=0xffffffff dw=0`), each submitting 8,340 vertices, plus a 2,400-vertex and a 366-vertex × 10-instance draw. That is ~22,740 vertices per frame over 157,502 across the sample.

So **vertices are submitted in healthy counts** and the draw is not collapsing before the rasteriser. What follows from the depth dumps: the prepass writes depth (`dw=1`) with 8,340 vertices and the depth target still reads at its clear value in every sample -- and the colour pass writes colour with a full mask and reads zero. Both witnesses agree that no fragment survives. That places the fault in what the vertex shader computes from its uniforms: every vertex is transformed outside the clip volume.

The shader keys for those draws are in the `K` lines: the prepass runs vertex `5b120bbfcd3f2fef_b` / fragment `f60860d120dc8735_b`, and the neighbouring colour pass `076e487a86fc4eab_b` / `20ca484afb5d9d95_b`.

Two probe-joining traps this run exposed: the pass dump's `D` line and the `vdraw` line **are offset by one pass** (vdraw pass 8073 reports 512x288 while `D` pass 8073 reports 1024x576), so join on the target size rather than trusting the number; and `every:N` dumps only frame `f % N == N/2`, so a pass present in a `vdraw` line need not appear in a `D` line at all.

### Pick up here

> **Correction, made after this section was written: the uniform *contents* below are an instrument artefact, not a finding.** The `B` line's `f=` and the slot summary printed the `MTLBuffer` object instead of its bytes; with that fixed, the same bindings hold ordinary floats -- `c14` a unit basis plus a world-space translation, `c15` a scale. See *The slot read was reading the MTLBuffer object, not the buffer*. **Everything below about which slots a shader binds, and about `reg = c - 3`, still holds. Every sentence about what a block holds as "integer bit patterns" does not.**

**The world's two vertex shaders read different slots, and the offset of 3 is correct ABI.** The prepass shader `5b120bbfcd3f2fef_b` (`.../metal_shader_cache/cas/shader/<hash>/mac/<key>.json`, key `bindings`) declares four constant-buffer bindings at argument ids 0-3:

| binding | arg id | NVN slot |
|---|---|---|
| `vp_c5` | 0 | **reg 2** |
| `vp_c9` | 1 | **reg 6** |
| `vp_c6` | 2 | **reg 3** |
| `vp_c4` | 3 | **reg 1** |

The colour-pass shader `076e487a86fc4eab_b` declares two: `vp_c4` -> reg 1 and **`vp_c3` -> reg 0**.

So "slot 0 is not the transform" holds for the prepass only. The colour pass's shader **does** read slot 0, as `vp_c3`, and its MSL reads that block at fixed rows -- `_m0[0].y`, `_m0[1].y`, `_m0[2].y`, `_m0[3].y` and row `_m0[8]` -- so slot 0's first four rows are its matrix and its 256 bytes (16 `float4` rows) match exactly. `vp_c4` at slot 1 is read as `_m0[int(_76)][_78]`, a dynamic row index into an 18,432-byte block, so it is a per-instance row array rather than one matrix. `_16` is `struct { float4 _m0[4096]; }` -- an unbounded row array, not a 16-float block.

**The offset of 3 is documented, so the reflection's slot numbers are right.** `reflect()` in `dmsh_build.py` computes `reg = n - 3` for a member named `<stage>_c<n>`, and `dmsh_abi.h` states the convention outright: `DMSH_KIND_CBUF // uniform buffer slot reg (c[3 + reg])`. Constant registers c0, c1 and c2 are the driver's own segments -- c0 the storage-buffer address tables, c1 the shader's own constant segment, c2 the texture/sampler handle tables -- so the title's own uniforms start at c3 = slot 0. `c4` -> slot 1, `c5` -> 2, `c6` -> 3, `c9` -> 6 is therefore exactly right, and the "off by 3" suspicion is closed: the shader reads the slots the guest binds.

**Those five slots read as integer bit patterns, not matrices.** With `DM_NVN_PASSDUMP=every:60` the new `B` line prints each cbuf binding's resolved address and its first four floats. Joined to the 2048x1152 passes (64 passes appear in both logs), the **prepass's** binds at reg 1/2/3/6 read like `f=0,0,2.07334e+15,1.70958e-43` and `f=1.62124e+23,1.05329e+21,1.06814e-05,8.44843e+20` -- denormals (`1.70958e-43` is the integer 122 read as a float) and 1e+20-scale values. A matrix row is not there. This survives `DM_NVN_UB_DEFER=0`, where no inline update is deferred and raw memory is exactly what the shader reads, so it is not a shadow artefact.

**The colour pass reads slot 0 and its rows are integers too.** Filtering the `B` lines to passes whose vertex-stage key is `076e487a86fc4eab_b` leaves 7 passes (F-level pass 7968, 14324, 20741, 27202, 33628, 40544 -- the same values each time). Its two bindings are `reg 0 size=256` and `reg 1 size=18432`, and the first four floats of each read `f=2.8026e-45,0,1.4013e-45,0` and `f=0,0,1.42742e+13,1.70958e-43` -- integers 2, 1 and 0 read as floats, then a 1e+13 value. So slot 0's matrix rows, the ones the MSL reads at `_m0[0..3]`, are integer bit patterns for the first draw of every sampled pass. The finding holds for both shaders, on different slots.

**The probe had to be fixed twice to say that truthfully**, and both are traps for the next run:

- The `vdraw` probe and `CBDUMP` both read `u->addr`, the guest address. The draw does not: when an inline uniform update is deferred inside the pass, it binds a **shadow** -- `ubd_shadow` when the updates cover the whole binding, `ubp_get` when they cover only part (`nvn_mtl.m`, the `NVN_RB_CBUF` branch). So both instruments can print a copy the shader never sees. The `vc-run.log` counters confirm the mechanism is live: `in-pass uniform updates deferred 984`, `partly covered 754`.
- Reading the shadow's address through `mtl_addr` returns nothing, because the ubs ring and the per-frame arena are not registered memory pools -- indistinguishable from a block of zeros. `ubd_read` gives the shadow's bytes directly. A first attempt that read `gpu` through `mtl_addr` reported `f=0,0,0,0` for all 662 binds, which was a mapping failure, not zeros.

**The third instrument gap is closed, and it exonerates the shadow path for these slots.** The `B` line used to test `ubd_covers` only, so a binding the deferred updates covered only *partly* printed `shd=0` while the draw actually bound `ubp_get`'s shadow. The probe now captures the pointer the draw already resolved and reads its first four floats through it, so `shd` is tri-state: **0** none, **1** full shadow, **2** partial shadow. No extra shadow is created -- `ubp_get` caches by `(lo, hi, g_pend_gen)`, so the second call reuses the draw's entry -- and `CBDUMP` still writes `u->addr`, the guest address, as ground truth.

Measured over 1,859 cbuf `B` lines in one 45 s run: **1,849 `shd=0`, 0 `shd=1`, 10 `shd=2`.** The partial ones are all `st0 reg0 size 65536` and read plausible constants -- `f=512,288,0.00195312,0.00347222` (a viewport and its reciprocals) and `f=93,11,0.0107527,0.0909091` -- so the mechanism carries real data when it fires. **Neither world shader's transform bindings is among them.** The colour pass's `076e487a86fc4eab_b` binds `reg0 size=256` and `reg1 size=18432` with `shd=0` in all 7 sampled passes, so its integer bit patterns come straight from guest memory with no shadow in between.

**The offline check is closed: the mapping is right**, so the blocks the guest binds at slot 0 (colour pass) and slots 1/2/3/6 (prepass) genuinely carry no matrix at their starts -- and with the partial shadow now readable, no shadow stands between those blocks and the shader either.

**The guest's own writes are logged already, and they do not touch those blocks.** The replay prints every `UpdateUniformBuffer` as a `Y update_ub` line with its destination and first four floats, and every `copy_b2b` and fill as its own `Y` line. Over the ten sampled frames: **10 `update_ub` calls, 0 copies, 0 fills**, and all ten write 64 bytes at `0x888bc5a010` -- inside the 64 KB block that carries the partial shadows. That is about 1.7 calls a frame, which matches the residency line's `in-pass uniform updates deferred 1005` over ~600 frames. So the title does not hand its transform to the GPU through `UpdateUniformBuffer`.

**What those bindings hold instead does not change.** Of **119 vertex-stage uniform bindings sampled across the ten frames (672 samples), 117 are identical at every sample** and only two vary: the 64 KB block, whose first row cycles `512,288` -> `1,1` -> `93,11` -> `33,8` (resolutions and their reciprocals), and a 352-byte block at reg 7. The world's transform bindings are among the 117: reg 6 (43,456 B) reads `4.59177e-41,0,4.06377e-43,0` at every sample, reg 1 (2,432 B) `1.60712e-40,0,4.47014e-43,0`, reg 3 (192 B) `0,0,-2.35335e+09,1.70958e-43`, and the colour pass's slot 0 (256 B) `2.8026e-45,0,1.4013e-45,0` in all seven.

**Three limits on that reading, measured rather than assumed.** The `B` line prints only row 0, 16 bytes of each block, so a matrix could sit deeper. Identical values across ten samples prove the content does not vary, not that it is never rewritten. And a guest CPU store into its own buffer memory appears in no replay op at all -- so "no update op touches the block" is not "the guest never wrote it". What is established is narrower and still useful: the transform does not reach the GPU through `UpdateUniformBuffer`, and each block's row 0 is integer bit patterns that do not change between sampled frames.

**The write watch answered it: the title rewrites those blocks during the run.** `DM_NVN_UB_WATCH=1` puts a stamp and `nvn_dirty_protect` on each binding at the `B` line and prints `W … tracked= written= times=`; the next sighting of the same address asks `nvn_dirty_since`, so a guest write in between faults that page and is reported. Every guest memory pool is already a tracked range (`nvn_dirty_add_range`, `hle_nvn.c`), so nothing needed registering. Over 1,697 sightings on 374 binding addresses, all tracked: **405 sightings report a write and 95 addresses are written at least once**; the other 279 never are. The world's transform blocks are in the written set -- reg 6 at 43,456 B in 11 of 66 sightings, reg 1 at 2,432 B in 8 of 48, reg 2 at 1,296 B in 2 of 15, reg 3 at 192 B in 3 of 23, and the colour pass's 18,432-byte slot 1 in 2 of 12. **So "written once at load" is refuted: the title writes them repeatedly, and row 0 still reads the same integers at every sighting.** What it writes leaves row 0 alone, which puts the matrix -- if there is one -- deeper in each block.

Four caveats on the count. A fault releases the protect run's pages until the next sighting protects them again, so `written=1` means *at least one* write in that interval, a floor rather than a rate. A host write stamps a page too (`prep_write`), and a GPU write is not seen at all. The address table holds **1024 entries** (`UBW_N`), and past that it prints `RED_ONCE(93, "uniform write watch table is full …")` and **stops watching later bindings without failing** -- this run used 374 of 1024, so there is headroom, but a longer run on a title with more distinct bindings can go quiet part-way and look like "nothing writes these". Check the log for that warning before reading a run's `written=0` as evidence. And the watch costs real time: the 45 s run reached frame 510 where the unwatched one reached 630, and this run had to be killed rather than ending on its alarm -- so it is a short-run diagnostic, and narrowing the protection to named ranges is the next improvement.

**The next question is what the writes change.** Row 0 holds still, so compare whole blocks across sightings: `DM_NVN_CBDUMP=<dir>` with `DM_NVN_CBDUMP_KEY=<key>` saves each draw's block byte for byte, and diffing two frames' files for the same address says which rows the title moves. A matrix that appears deeper would name the offset the shader reads; a block that never changes past row 0 says the transform is not in that buffer at all.

The `vdraw` probe also summarises all 16 slots over the whole block and, with `DM_VDRAW_ROWS=1`, prints every nonzero row of any block holding a dozen or more real-number floats. Note its `first real row -1:` lines print a **stale** `f` buffer when a slot has no real floats -- the string is only filled when `first >= 0` -- so those values are the previous slot's and mean nothing.

**Run recipe** (all data on the external volume):

```
cd nxnative/dm/host
make GAME=0400C3F00006E000 -j8 dmhost
W=/Volumes/Data/Dev/nxhost/.gamedump/MarioKartWorld
DM_WINDOW=1 DM_MEM_CAP_GB=48 DM_MSL_DIR=$W/root/build/cache/metal_shader_cache \
DM_ROMFS="/Volumes/Data/Switch/Mario Kart World/917504/romfs" DM_SAVE=$W/save DM_TEMP=$W/tmp \
DM_CTL=$W/ctl.txt ./dmhost $W/patched > $W/logs/run.log 2>&1
```

Diagnostics worth knowing: `DM_VDRAW_LOG=1` (per-pass depth/mask/viewport/scissor + vertex UBO), `DM_VSTORE_LOG=1` (store verdicts), `DM_NVN_PASSDUMP=every:<n>` (attachments and binds by serial), `DM_NVN_GPUPROF=every:<n>` (per-pass timing table), `DM_NVN_ALLOCPROF=1` (residency census), `DM_CTL` commands `shot`, `texraw`, `texdump`, `passdump`, `dump`.

### The slot 0-3 read, done per draw: there is no transform there

> **Superseded.** The readings below were produced by a pointer bug in the instrument, not by the game -- see *The slot read was reading the MTLBuffer object, not the buffer* further down. The blocks hold ordinary floats, including a unit basis and a world-space translation. Kept as instrument history, not as a finding.

The `vdraw` pass line samples **one draw per pass**, and stage 0 binds slot 0 at hundreds of distinct addresses in a run, so one sample cannot say what a later draw reads. `DM_VDRAW_DRAWS=n` in `nvn_mtl.m` closes that: `vdraw_draw_watch()` reads the vertex stage's slots 0-3 at **every** draw of a pass that has depth and colour, skipping a slot whose binding is unchanged, and prints each binding's first 16 words in hex plus its row 8. A 45 s run with `DM_VDRAW_DRAWS=400` printed **400 bindings over 159 distinct addresses** before the cap stopped it (`vdraw: DM_VDRAW_DRAWS cap reached, later bindings not shown`).

**No 4x4 transform in any of them.** Decoding each record's hex words as little-endian floats and testing every 1-float offset for an orthonormal 3x3 -- unit-length, mutually perpendicular rows, a test that survives the zeros a matrix contains and does not depend on the row grid -- finds **0 hits in 400**. A matrix would show a row of three unit-length, perpendicular vectors; nothing does.

**The blocks are 8-byte-stride records, and that is what the "2-float shift" is.** Every other 32-bit word is zero:

```
slot 0 size 384 rows 24  w: 00004000 00000000 00000185 00000000 008125d1 00000000 00000000 00000000 bcca0000 00000100 ...
```

As floats that reads `2.3e-41, 0, 5.4e-43, 0, 1.2e-38, 0 ...` -- integers as floats. A row boundary in the row printer therefore lands between two records of *a 4-byte value and a 4-byte zero*, which is exactly why consecutive printed rows looked like they overlapped. The block is a record array, not a matrix, and the 8-byte stride is why `%.6g` could not separate the two.

Slot 0's sizes in the 400-draw sample: **384 B (29), 512 B (28), 128 B (21), 768 B (7), 576 B (7), 256 B (3)** -- so a size alone names no draw, and "the 768-byte block" is one of six shapes.

**Two independent cross-checks on the same build agree.** `nxnative/dm/tools/vdraw_slots.py` over the per-pass row log -- 637 blocks in 628 full-mask passes -- reports **0/637 matrix-shaped 4x4 in every one of the 16 slots**. A flat-stream test that reconstructs each block's floats and searches for an orthonormal 4x4 at every 1-float offset finds **0 of 7,014 blocks**. So "no matrix" is not an artefact of looking at the wrong slots or the wrong row alignment.

**And the colour pass's shader does not read slot 0.** The pass runs **7 distinct vertex shaders** -- `50a275e9d32af1c7_b` in 64 of 372 full-mask colour passes, then `a032c25f0e940a2f_b`, `8c4284bece28616f_b`, `8b9900cb243803d8_b`, `0bd62f72ce386929_b`, `6773916ae36fd3ef_b`, `fdef50a1c55bdde3_b` -- each with its own descriptor set. The dominant one declares:

```c
constant _10* support_buffer [[id(0)]];
constant _16* vp_c0  [[id(1)]];  constant _16* vp_c1  [[id(2)]];
constant _16* vp_c14 [[id(3)]];  constant _16* vp_c15 [[id(4)]];
constant _16* vp_c9  [[id(5)]];  constant _16* vp_c4  [[id(6)]];
const device _31* vp_s0 [[id(7)]]; const device _31* vp_s1 [[id(8)]];
```

With `slot = c - 3`, that is **c4 -> slot 1, c9 -> 6, c14 -> 11, c15 -> 12**, plus two storage buffers. Its fixed matrix reads are `_m0[1..4]` of `c14` (slot 11) and `_m0[1]` of `c15` (slot 12); `c4`'s reads are dynamic row indices (`_m0[int(_76)][_78]`), a per-instance row array. **Slot 0 is read by none of the seven.** The earlier "the colour pass's shader reads slot 0 as `vp_c3`" was about `076e487a86fc4eab_b`, which is a neighbouring shader and not in this pass's key list at all -- so its slot 0 is not the colour pass's matrix, and its 256-byte block is not either.

**Two limits on the instrument, both cheap to close.** It prints only 16 words -- 64 bytes, 4 rows -- per binding, so the shader's `c14` row 4 at bytes 64-79 falls just outside the window; widening the word count to the block's size would cover it. And the 400-binding cap leaves the sample at 159 addresses, not the several hundred stage 0 binds in one run; the binary is now built, so a larger cap costs only a run.

### The slot read was reading the MTLBuffer object, not the buffer --- read this before the two sections above

**The reading above is wrong, and the bug is in the instrument, not in the game.** `mtl_addr()` returns the `id<MTLBuffer>` in its `buf` out-parameter, and every caller that wants bytes goes through `[(__bridge id<MTLBuffer>)mb contents]` before adding the offset. Three diagnostic sites did not: the `B` line's `f=` fallback, the `vdraw` slot summary, and this section's per-draw watch all did `memcpy(dst, (const uint8_t *)mb + off, n)`. That reads the **buffer object's own memory** at that offset -- isa pointer, retain counts, inline flags -- which is exactly why every block "held 8-byte-stride integer records" with small integers where floats should be, and why the numbers looked like `2.3e-41`, `5.4e-43`, `1.7e-43`: those are `122`, `4` and `123` read as floats, from the object's fields.

**The falsifying measurement.** `DM_NVN_CBDUMP` writes a binding's bytes with `fwrite((const void *)u->addr, ...)` -- a raw read of the guest address, through no cache and no shadow -- and names the file after the same pass number the `B` line prints. For 50a275e9d32af1c7_b at pass 6386 (`shd=0`, so the shader is given guest memory):

| reg | `B` line `f=` (before the fix) | guest memory at the same address |
|---|---|---|
| 1 | `0, 0, 0, 0` | `-0.934952, 0, 0.354773, 304.267` |
| 6 | `2.57e-11, 1.67e-43, 2.35e-11, 1.67e-43` | `0, 0, 0, 1` |
| 11 (`c14`) | `3.77e+27, 6.8e+25, 1.8e+25, 201.4` | `2246.04, 308.34, 5061.48, 0` |
| 12 (`c15`) | `0, 0, 0, 0` | `1, 0, 0, 0.561` |

Every one disagrees. `pool_find` was checked and returned the correct pool with `contents + (addr - base) == addr` (`exact=1`), and `pc_get` agreed with it, so the lookup was never the fault -- only the final dereference.

**After the fix the uniforms are ordinary float transforms.** `c14` (slot 11) is a basis with a translation, read straight out of the guest's own memory: rows 1 and 2 are `(0.49531, 0.59787, -0.63026)` and `(-0.78626, 0, -0.6179)` -- each unit length to three digits and perpendicular to 1e-4 -- row 0 carries `(-2357.1, 246.88, 4885.1)`, and `c15` (slot 12) is `(1, 0, 0, 0.561)` over `(0.34907, 0.4, 0, 0)`, a scale. Over 952 draws of the world pass, the corrected watch finds a unit, perpendicular row pair at word 4 of `c14` in **952 of 952**, an orthonormal 3x3 at word 0 of `c4` (slot 1) in **952 of 952**, and a basis at word 9 of the 43,456-byte slot 6 in 476.

**So the vertex uniforms are not the fault, and the two sections above must be read as instrument history.** "No 4x4 transform in slots 0-3", "the blocks are 8-byte-stride integer records", "row 0 reads integer bit patterns", and the two cross-checks that agreed with them were all computed from the same wrong pointer: `vdraw_slots.py` read rows the summary had printed, and the flat-stream scan read the same rows, so agreement between them proved only that one bug fed both. The `dm-shape` conclusion stands only as a description of an MTLBuffer object's fields.

**What the corrected read says about slot 0** (the `support_buffer` and the `vp_c3` neighbouring shader): a 384-byte block whose row 0 is `0.0078125, 128, 0.0078125, 1` -- reciprocals and a resolution, a viewport, not a record table. The 64 KB `st0 reg0` binding that the write watch reported is the same kind of block.

**The three fixes** are at `nvn_mtl.m` 7498 (the `B` line), 10015 (`vdraw_read_gpu`) and 10093 (the slot summary), all now `[(__bridge id<MTLBuffer>)mb contents]`. `nxnative/dm/tools/vdraw_blocks.py` decodes a per-draw log and judges a block by three tests -- all-zero, an affine 4x4 at the shader's read window, and a unit/perpendicular row pair -- with `--target 2048x1152` to keep a key's shadow pass (128x128) out of the world pass's rows.

**The next question is no longer "are the uniforms right".** They are: a unit basis and a plausible world-space translation reach the vertex shader on the colour pass. Whatever empties the world target is downstream of that.

### The screen has a sky; the pass called "the world" still writes an empty, unregistered target

**A clean run -- every probe off -- is lit, but the 27.6 % frame is a 2D loading map, not sky over ground.** 2026-11-07, `DM_WINDOW=1`, no `DM_VDRAW_*`, no `DM_VATTR_VALS`: `nxnative/dm/tools/pngstat.py` measures `shots/clean1.png` at **27.6 % lit pixels over 1,647 coarse colours**, histogram-topped by `#006688`, `#005588`, `#004477` above `#aa6644`, `#999944`, `#aa9955`. That was read as sky over ground; scanning the frame in 128-row bands shows **no horizon at all** -- every band mixes blue (23-79 %) with tan (6-61 %), the bottom band alone reaching 79 % blue -- which is an illustrated map's ocean and islands, not a sky line. The driven runs settle it: `drive-1..3.png` carry the same 27.6 % / 1,600-colour histogram and are the World Map loading screen (logo and loading wheel), while the title/attract frames are the darker `#ffffff`-topped ones. So the frame is *lit* (the conclusion that matters), but it is a loading screen: it cannot be evidence about the 3D sky, and it precedes the shader work entirely.

**Two things the same runs measure.** The content occupies only the **top-left 53 %** of the 3840x2160 window -- 2048/3840 and 1152/2160 -- so the present path is placing the 2048x1152 image 1:1 instead of scaling it; the rest of the window is black, which is why a single eyeball can read "black screen" from a frame that has a picture in it. And a `texdump` frame contains a 2048x1152 colour target at **94.1 % lit with no black grid cell**, whose serial appears in **no** `vdraw` line at all.

**The world pass's own target is still empty, and is not even a host texture.** Reading the serial the pass line prints (`target 2048x1152 fmt 63 ser N`) with `texraw` answers `[texraw] ser=N: no host texture`; reading its depth serial (`fmt 260` = Depth32FloatS8) gives 37 MB of zeros at the documented `y*bpr + x*4` layout. A greedy `sed` over the pass line takes the *depth* serial, which is how the first attempt at this measured the depth target and reported "all zeros" for the colour -- pick the first `ser` field explicitly.

**So the frame's picture does not come from the pass the log calls the world.** A `vdraw` line is printed only for passes that have both depth and colour, so a pass with no depth attachment is invisible to it -- and the target that holds the scene is exactly such a target, unnamed by any line.

**`DM_VDRAW_ALLPASS=1` named it.** With that switch (and `DM_VDRAW_LOG=1`) the host prints one `vdraw2:` line per pass that has any colour target, with each attachment's size, format and serial -- 23,106 lines in a 36 s run. Joined to a `texdump` of the same frame (201 targets, 8 of them 2048x1152):

| serial | fmt | depth | pass | vertex program | measured |
|---|---|---|---|---|---|
| 34025 | 63 | **no** | 27105 | `4cb2f674ba19f335_b` | **37.6 % lit, the scene** |
| 34527 | 13 | no | 27056 | `afcc9dc69e53accb_b` | 100 % lit but **a flat `#808000` fill** |
| 44715 | 63 | yes | 16590 | `1ee7ea5a03bdd780_b` | 41.7 % lit |
| 44722 | 63 | yes | 16591 | `1ee7ea5a03bdd780_b` | 39.0 % lit |

**The scene is `4cb2f674ba19f335_b` at 2048x1152 with no depth attachment** -- a pass the old line could never print -- and its grid is unmistakably a picture: bright sky along the top right (`d5d3c6`, `eaeae1`, `9dc3cb`), darker ground tones across the left and middle (`61655f`, `4a574d`, `232d29`). So the composite that reaches the window is not the world pass, and the world pass is not where the picture is made either.

**A target that measures 100 % lit can be a flat fill.** Serial 34527 is a uniform `#808000` across all 2048x1152, so read "lit" beside the colour spread and the grid, never instead of them; a single percentage would have called that the picture.

**The world program's own target stays unreadable that way.** `50a275e9d32af1c7_b` prints its target serial on every pass (46661, 46650, 46639 in the sampled frames), but `texraw` answers "no host texture" for it and it was not among the dumped frame's targets, so neither dump path reaches it. Dumping it at pass end, from the texture the host itself holds, is the next instrument.

### Dumped at pass end, the world pass ends empty

`DM_VDRAW_PASSSHOT=<path with %d>` copies a pass's colour attachment into a shared buffer **on that pass's own command buffer**, after the render encoder closes, and writes the file when the submission completes -- so the file is this pass's output, not what the texture held before it. With `DM_VDRAW_SHOT_FRAME` (start frame), `DM_VDRAW_SHOT_MAX` (37 MB a dump) and `DM_VDRAW_SHOT_NODEPTH`.

**Three MTL4 requirements, each learned from a run that read zeros.** The readback buffer must be added to the residency set (`res_add`/`res_commit`) or the GPU never writes it; an MTL4 command buffer has no `blitCommandEncoder` (use `blit_open` + `enc_b_copy_texture_buffer`) and no `addCompletedHandler` (use `g_commit_blocks`, which runs in the commit's feedback handler); and the copy must be encoded after the render encoder ends. The first two aborted the host outright, the third read zeros -- all twelve dumps of one frame, including a pass that provably had content.

**What it shows, for the frame around pass 123300.** Every pass in this table writes the same 2048x1152 colour target (serial 65003 unless noted), in command order:

| pass | vertex program | depth | measured at pass end |
|---|---|---|---|
| 123304 | `3ede841f23b77616_b` | yes | 5.9 % lit, luma 7 |
| 123305 | `c4e5830692350b3f_b` | yes | **100 % lit, luma 108** |
| 123306 | **`50a275e9d32af1c7_b`** | yes | **0.0 % lit, luma 0** |
| 123307 | `a032c25f0e940a2f_b` | yes | 6.1 % lit, luma 7 |
| 123338 | `7eb55d684ac7fa92_b` | no | 0.3 % lit (serial 34025) |
| 123339 | `b52555f88038f0fe_b` | no | 7.8 % lit (serial 34025) |

**The world colour pass leaves its target completely empty, and the pass immediately before it had filled that same target.** So the clears are not the story and neither are the uniforms: `50a275e9d32af1c7_b` runs with a full colour mask, a full-target viewport and scissor, correct uniforms, 8,340 vertices and 586 draws, and writes nothing. The next question is the one this instrument was built for -- what that program's vertex stage emits -- and it is now measurable one pass at a time instead of inferred.

### The world pass draws 18 indices across zero instances

**Its draws are multi-draw-indirect, so `di->count` is 0 by construction and says nothing.** `DM_VATTR_VALS` now prints the argument record the draw reads (indexCount, instanceCount, firstIndex, baseVertex, baseInstance), and for `50a275e9d32af1c7_b` at the world pass:

```
vattr 50a275e9d32af1c7_b target 2048x1152 chmask 0xffffffff: 16 attrs, count 0, indexed,
       mdi_cnt 0x85d32059c0 i 0 live 1, first 0
  mdi record 0x85d32053c0: indexCount 18 instanceCount 0 firstIndex 0 baseVertex 0 baseInstance 0
```

**`indexCount 18` with `instanceCount 0` rasterises nothing.** That is the empty target: not a clear, not a transform, not a mask -- the pass asks the GPU for zero instances of eighteen indices, and the GPU duly draws nothing. It also explains why every other reading came out correct: the state *is* correct, and the vertex shader is never asked to run for an instance that does not exist.

**Why the count is zero is the next question, and the asymmetry points at it.** An index count of 18 is static data the guest would write once; an instance count is the kind of number a GPU-driven cull updates every frame. So the two live candidates are (a) the title's own cull really did produce zero instances, and (b) the count is written by a dispatch whose result the draw never sees -- an ordering or aliasing fault on the host side. `DM_NVN_INDLOG` prints each indirect draw's arguments **at encode and again as the GPU left them**, which separates those two directly: if the pair is `18 0` both times, the guest never wrote a live count; if it changes, the write lands somewhere the draw does not read.

**The census: 27,068 of 27,192 world-program records say `instanceCount 0` after the GPU completed.** `DM_NVN_INDLOG=200000` over 200 s covers 27,192 argument records on passes running `50a275e9d32af1c7_b` (matched exactly on the pass number). `instanceCount` is 0 in **99.5 %** of them; only 124 carry 1..13. `indexCount` is ordinary throughout -- 3 in 15,640, 18 in 8,840, then 15, 6, 516, 258 -- so the records are populated with real geometry and the instance field alone is empty. The at-encode pair is `(<indexCount>, 0)` too.

**Two readings of that, and the at-encode value does not decide between them.** The host reads the record on the CPU when it encodes, so "at encode 0" is what the record held *before* this submission's GPU work -- it cannot show what a cull wrote earlier in the same submission. What the post-completion read adds is that the value is still 0 after the frame finished: either the title's cull produced zero instances (and the real hardware would draw nothing either, which the attract loop visibly disproves), or the cull's write never reaches the record the draw reads. The second is now the leading reading, and the next measurement is whether any dispatch in the frame binds and writes the buffer containing those records.

**A compute shader does bind the record read-write, and no write to it is recorded.** The probe remembers the first record address and reports any storage binding whose range covers it, with `sbw_hits` for a recorded GPU storage write:

```
watch 0x89a32053c0: bound by st 5 shader 3aa955bf42b91d65_b reg 2 rw addr 0x89a32053c0 size 1536
watch 0x89a32053c0: bound by st 5 shader fe9a852085e96077_b reg 2 ro addr 0x89a32053c0 size 1536
mdi record 0x89a32053c0: ... instanceCount 0 ... | sbw_hits 0        (all 24 samples)
```

So a compute pass is meant to fill these counts, it binds the 1,536-byte record block at register 2 as `rw`, and **`sbw_hits` never reports a write to it**. Two explanations remain and they are separable: the dispatch runs but writes nothing (its own indirect thread count is zero -- a chain), or the write happens without being noted (`sbw_note` skips a slot the shader's `sb_ro` marks read-only, and a write through a different binding or an image store would not be seen). The next probe prints, at that binding, the `sb_ro` bit and the dispatch's thread count.

**Both of those are now closed, and the record does not change at all.** The bind report gained `sb_ro`, and the watched shader's dispatches print their counts and the record before and after the GPU runs them:

```
watch 0x8472e053c0: bound by st 5 shader 3aa955bf42b91d65_b reg 2 rw ... sb_ro 0
watch 0x8472e053c0: bound by st 5 shader fe9a852085e96077_b reg 2 ro ... sb_ro 1
watch dispatch 3aa955bf42b91d65_b: direct groups 3 1 1 threads 32 1 1 ...; record before 18 0 0 0 0
watch dispatch 3aa955bf42b91d65_b: record after 18 0 0 0 0  (unchanged)     (24 of 24)
```

`sb_ro 0` means the host does treat the slot as writable, so "the write was not noted because the shader marks it read-only" is wrong. `3 groups of 32` means the cull launches, so "the dispatch launches nothing" is wrong. And the record is **byte-identical before and after**, so this kernel -- the one that binds the record read-write -- does not write the record at all: it stores to its own output list (`cp_s3._m0[_588]` and `_m0[_592]` in its MSL, plus a counter at `cp_s1._m0[0]`).

**What that leaves.** The record's `indexCount` is right and its `instanceCount` is 0, the one dispatch that binds the block does not touch it, and nothing else reports a write to its page. So either the record is filled by a shader the watch never saw write (a different binding, an image store, or a pass that runs before the watch was armed), or nothing fills it at all and the title expects these counts to arrive some other way. The next probe widens the comparison from the 20-byte record to the whole 1,536-byte block across that dispatch, which distinguishes "this kernel writes elsewhere in the block" from "this kernel writes nothing here".

**Widened to the whole block: still nothing. 0 of 1,536 bytes change, in all 24 samples.** The probe now records the binding's size and diffs every 4-byte word of it across the dispatch:

```
watch dispatch 3aa955bf42b91d65_b: block 1536 bytes across the dispatch: 0 words changed     (24 of 24)
```

and the kernel's own reflection shows four storage buffers -- reg 1 read-only, regs **2, 4 and 5 read-write** -- so the block at register 2 really is one of its declared outputs. It is bound as an output and nothing in it moves.

**The A/B says the pass *is* the picture, which makes the zero records the cull working, not failing.** `DM_VDRAW_SKIP=<key prefix>` drops every draw of one vertex program and leaves the rest of the frame alone. Two 38 s runs, screenshot at the same point:

| arm | lit | palette |
|---|---|---|
| baseline | **27.6 %** | sky `#006688`, `#005588`, `#004477` over ground `#aa6644`, `#999944` |
| `DM_VDRAW_SKIP=50a275e9d32af1c7_b` | **2.1 %** | white and yellow UI on black |

Removing that program removes the world. So the world pass draws the visible scene, and "the pass draws nothing" is wrong at the frame level: the 99.5 % of records with `instanceCount 0` are draw entries the cull correctly discarded, and the 124 with 1..13 are the ones that draw. A cull writing zero for most of its input list is what a cull is for.

**So the chase was aimed at a real pass by a wrong mechanism.** The empty reading in the section above came from a single pass's own target at one frame, and a pass that clears and whose draws are all culled in that frame reads exactly zero -- which is not the same as the pass never contributing. Two things to carry forward: judge a pass by an A/B on the picture, not by one target at one instant; and when a cull is in the chain, ask which records are *live* rather than why most are zero.

**What this leaves for the actual question.** The world is drawing. The remaining gap, if there is one, is what is *missing* from the picture rather than why the pass is silent -- which needs a reference frame and a list of what should be in it. The instruments for that are now in place: `DM_VDRAW_SKIP` to remove one program at a time, `DM_VDRAW_PASSSHOT` to read any pass's output, and `pngstat.py` to compare two frames by number.

**What the vertex stage is fed, for the record** (`DM_VATTR_VALS=6`): the prepass submits **8,340 indexed vertices** with attribute 0 at offset 0, stride 40, format 34, reading floats (`-0.301, 0.423, -0.044` at vertex 0), and binds `c5` at slot 2 as **2,688 bytes** -- 42 rows, enough for the `(w * 48) >> 4` row index its MSL computes as long as `w` stays under 56. The colour-pass program `50a275e9d32af1c7_b` binds 16 attributes over one stream of stride 8, with slot blocks 192 B at 11 and 12, 2,432 B at 1 and 43,456 B at 6.

### The answer table's `tex` row never reaches an Ampere texture: the type is the instruction's own dimension field

**The job document was right all along, and the row still cannot change the MSL.** The build writes each job to a temp work directory and hands the path straight to `dmsh_xlate`, so the document was gone by the time anything could read it. `DM_JOB_DUMP=<dir>` now keeps a copy (`dmsh_build.py` `xl()`), and the capture for the mismatching shader reads:

```json
{"key": "d92d9b75e2cc7dad", "stage": "ps", "tex": {"0": "3d", "1": "3d"}, "img": {}, "attr": {}, "fout": {},
 "c1": "", "arch": "sm86", "debug": true, "reduced": true}
```

So `FACTS[key]` reaches the document under exactly the key `Get("tex", slot)` reads (`_job["tex"]` is a `JsonObject`, `t[slot.ToString()]` its value) — the writer and the reader agree. And the rebuilt MSL for `d92d9b75e2cc7dad_b` in the new chain `4af3b2a70fef` still declares `texture2d` (3 `texture2d`, 0 `texture3d`).

**The reason is the instruction, not the table.** The Ampere texture sample takes its type from its own dimension field and never asks the table:

```c
// InstEmitAmpereMem.cs, ATex
TexDim dim = ATexDim(context, x.Bits(61, 64));   // 0 _1d, 1 _2d, 2 _3d, 3 Cube, 4 Array1d, 5 Array2d, 7 ArrayCube
SamplerType type = ConvertSamplerType(dim);
```

`QuerySamplerType` is reached only from the **Maxwell** `TEX` path (`InstEmitTexture.cs:1140`), from bindless handles (where the type is hardcoded 2D/3D by the query), and from `TXQ`. So an answer-table `tex` row is inert for every Ampere sample by construction — not a broken lookup, and not a cache hit. The two rows in `shader_facts_manual.tsv` should be dropped: they cannot take effect, and keeping them hides that.

**What that leaves is the mismatch itself, and it points the other way from the earlier reading.** `d92d9b75e2cc7dad_b` declares slot 0 as 2D because the shader's own instruction says so; the game binds a 3D texture there (NVN target 2, Metal type 7, format 0x49). So the shader is *not* asking for a 3D read — the earlier "both programs really sample a 3D texture" was an inference from the bound descriptor, and the instruction contradicts it. The host's `tex_fit` already bridges "wants 3D, holds 2D" and "wants 2D, holds cube", but has no case for "wants 2D, holds 3D", so it falls through to `tex_mis_note(..., "bound as is")` and binds a 3D texture to a 2D sampler. The next question is whether the dimension field is being read correctly for these shaders (`x.Bits(61, 64)` against NAK's `sm70_encode.rs`), and whether the host should make a 2D view of the 3D texture — that is the shape the run's 20 mismatches take.

### The dimension field was right, no view exists, and the slot now reads zero

**The field, checked against NAK, is correct.** `sm70_encode.rs`'s `set_tex_dim` asserts `range.len() == 3` and is called with `61..64`, which Rust treats as bits 61-63. Ryujinx's `x.Bits(61, 64)` delegates to `Field(lo, hi)`, documented `// Bits [lo, hi)` and computed as `hi - lo`, so it reads the same three bits — and bit 64 is `Rc`'s start (`Rc => Bits(64, 72)`), so nothing bleeds into `dst2`. The value maps are identical entry for entry (`0 _1D, 4 Array1D, 1 _2D, 5 Array2D, 2 _3D, 3 Cube, 7 ArrayCube`). The game's own bytes settle the value: `ps_shader.bin` records 295 (`d92d9b75e2cc7dad`) and 328 (`39b8dddb6ebad571`) carry **every** texture instruction at `dim = 1`, which is 2D, so the emitted `texture2d` is right and the answer-table rows were the wrong instrument.

**No view exists from a 3D texture.** `newTextureViewWithPixelFormat` refuses all of them, measured one process per case because each abort kills the process:

| base → view | result |
|---|---|
| 3D → 2D | abort: `source texture textureType (MTLTextureType3D) not compatible with texture view textureType (MTLTextureType2D)` |
| 3D → 2DArray | abort |
| 3D → Cube | abort |
| 3D → 3D | works only with `slices:1` |

So "wants 2D, holds 3D" cannot be bridged by a view at all. The host's own Vulkan layer (`dm/gfx/vk/hle_vk.m`) maps `VK_IMAGE_VIEW_TYPE_2D` onto the same call and hits the same wall; a real Vulkan driver (Adreno) does allow 2D views of 3D images, so this is a Metal limit, not a Vulkan one.

**So the slot reads zero.** `tex_fit` now returns `dummy_tex(MTLTextureType2D, NVN_DPF_FLOAT)` for that case, the same fallback the reverse case uses, and logs once (`319f5739`):

```
2D binding fallback: texture ID 337 is a 3D volume 64x64x64 (Metal format 140); zero 2D texture bound
```

First real run: that line appears **once**, and `[RED] texture type mismatch` is **0**, where the earlier run had `d92d9b75e2cc7dad_b` declaring slot 0 as 2D against texture 337. The unit test asserts the dummy's type, its resource ID, and that a `texture2d` read of it is zero (68 checks). The cost is the volume's data for that slot; the alternative, a per-frame blit of depth plane 0, would keep it at the price of a copy and view-cache invalidation.

**The picture at the reference frame is unchanged, and that is expected.** The 27.6 % / 1,623-colour frame is captured around frame 170, *before* the bind (first seen at frame ~1116 in a fast run), so the fix cannot show there. The same-scene A/B is still open: the attract loop's frame rate follows window focus (~4 fps unfocused, ~21 fps focused), so wall-clock shots land on different scenes — a 150 s run with the fix reached frame 3,022 and one without reached 858, and neither pair was the same scene. That comparison needs an event-triggered or driven run, not a clock.

**The sound was the app, not the host.** A Metal test binary opens no audio device; the noise stopped when the app hosting the session was restarted, and no `dmhost` was running at the time.

### The Grand Prix movie's handshake is healthy, and "first picture" was never a count

`DM_CV_STATE=1` (`hle_codec_video.c`) now counts the three sides of the decoder handshake: packets the client submits, output buffers it acquires and releases, and pictures the host actually delivers — once at the first five events and then every sixtieth, so a handshake that stops prints its last state. Driven with the correct tokens (`L+R~0.3` to start, then bare `A` — not `key A`), the run reached the Grand Prix and the 2560x1440 VP9 movie **played**:

```
[codec] state VP9 1 after rel +0: submits 822 acqs 820 rels 819 pictures 819 pend 0 fifo 1 held 3
```

819 pictures, no `30 submits with no picture` line, no `[RED] nn::codec` decode error. The earlier reading — "one picture and never an end of stream" — was a **logging artefact**: `[codec] … first picture` is printed once by construction (`if (!d->pictures++)`) and later pictures are not logged at all, while `end of stream` had simply not been reached because the stream was still running. So the frozen `race-50/60.png` frames were **not** a decoder deadlock; the handshake is fine.

**Sampled every 2 s across the movie, the screen never shows it.** Thirty captures (`mv-01..30.png`) through the title, the menus and the intro: 4.5 % lit and changing (title), then 28.4 % and changing (menus), then **identical pairs** (2-4 s freezes at `487d1ec7`, `a94f161e`, `71add293`), then `0.0 %` twice, 2.2 %, 5.3 %, `0.0 %`, and a frozen **3.8 %** for the last five samples. The movie starts at frame 2139 (101.6 s), so the whole window after it is black or a still while pictures keep arriving.

**No native-image call happens at all**, and the codec refused nothing: there is no `nvnNativeImage*` line in the run, so the game takes the CPU readback route (`ReadDecoderOutputImageRgba` / `Nv12`), and no `nn::codec` `[RED]` line fired — no picture was turned away for a region or a stride.

**But 19 shaders failed to load, and every one is a refused task/mesh program.** `[RED] failed to load shader <key>_b: cannot open …metallib` appears 19 times, and each key is among the 26 that `_b_build.json` records as `translation failed` with `Ampere 927 … task/mesh program (ISBERD/ISBEWR): no task or mesh pipeline in this host`. **Correction, 2026-11-08:** all nineteen keys are present in `shader_map.tsv`; the absent libraries are refused translations. These errors come from asynchronous prefetch at program creation, before the movie, and do not prove that the movie compositor uses a missing stage. A matched capture subsequently proved the movie writer and reader used separate Metal allocations for linear/sRGB descriptors of the same guest storage. Sharing that storage restores the displayed movie; the race still renders incompletely. Evidence, the fix and the independent mesh-draw gap are recorded in the game's [current rendering diagnosis](../nxnative/dm/games/0400C3F00006E000/README.md#current-rendering-diagnosis-2026-11-08).

**Open alongside it: a quarter-size tile in the top-left of the frame.** In both a 2D map frame and a 3D attract frame, the top-left **512x288** block differs markedly from the rest of the top band (mean colour `(78,91,84)` vs `(107,118,91)`, and `(68,102,84)` vs `(107,120,112)`). 512x288 is exactly 2048x1152 divided by four, which is the signature of a pass drawing at quarter resolution into the target's corner — the same shape at two different scenes makes it a host artefact, not scene content.

### Traps this hunt already paid for (do not re-chase)

- **`DM_CTL` takes bare button names** (`A`, `L+R`, `A~0.5`), not `key A`: `dm_ctl_exec` has no command prefix, so every `key A` line logged `[RED] DM_KEYS unknown key name: key A` and pressed mask 0. MKW's title also asks for **`L+R`**, not `A`. A scripted run that "did nothing" may be pressing nothing.
- **A rebuild after a same-minute `git checkout` restore can be skipped**: the restored file's mtime can be older than the object `make` compares it with, so the binary silently keeps the old build. `touch` the file before `make`, then `grep -ac <the new log string> dmhost` and check the timestamp before trusting a run.
- **`Attribute offset 0x5C is not valid`** -- benign: no guest draw binds that offset, and it lies past every vertex stride. `tools/shader_notes.py` lists the keys behind any translator note without a retranslation.
- **`N` in `nvn_fmt_mtl.c`** is a *texture* verdict; `vfmt()` is the vertex table and covers both leftovers (`0x22` -> `Float3`, `0x69` -> `Int1010102Normalized`, now CPU-unpacked).
- **Mario Kart World's sparse atlas copies must persist through the physical page table**: updating only the Metal image loses copied content on re-upload and can restore invalid ASTC bytes. The fix removes the broad pink course wash and reduces the dense race footprint; see [the current game measurements](../nxnative/dm/games/0400C3F00006E000/README.md#current-rendering-diagnosis-2026-11-08).
- **Mario Kart World's sparse heaps use the non-offset texture constructor**: the old offset-based probe falsely reported no support. Direct sparse GPU tests pass, but the full-game prototype still faults and remains opt-in.
- **`DM_NVN_GPUPROF=1` profiles frame 1**, which has five colour-only passes and no world: use `every:<n>`.
- **Texture serials are per run** -- a `texraw` must be issued in the process that printed the serial, and the passdump and the texraw must share one host.
- **The two probes print different enums**: passdump gives Metal formats, `vdraw` NVN ones. Join on pass number (63 == 92, 41 == 30, 41 == 115).
- **One dark capture proves nothing**: the attract loop is always fading; take two and compare.
- **`dmhost` is one binary per game**: check the `build: … profile` line before diagnosing a crash; a mismatch dies at `SetHeapSize`.
- **Any edit to `dmsh_build.py` bumps the chain** and orphans the shader cache; after such an edit run `dmsh_chain.py --header` and retranslate (which needs the game's carriers: `shader_split.py` with `DM_GAME` and the repo venv).

### Housekeeping left

- `~/dm-work/build/cache/metal_shader_cache/cas` (4.2 GB) still on the internal disk -- owned by the other repo's build tooling, not this run.
- The user's `front_mac.m` and `pad_apple.h` edits are uncommitted and untouched by this work.
