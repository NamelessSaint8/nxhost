---
quick_id: 261220-tjy
status: complete
---

# Drop GPU images drawn over at the same start after 8 idle presents

**Why.** Ocarina of Time's memory session tn10a (test app v27, 2026-12-20): during the first camera turn the GPU-written
images grew from 731 to 1,339 MiB, 747 MiB of them unused for more than 2 presents, and the kernel swapped out about 2 GB
of the game's memory with 760 MB available. An image over the same memory as a newer one (the game note's D32F target
whose side steps 514..526 texels: each size is an image of its own) is kept 60 presents by `evict_overlaps` and then saved
to the backing file by `image_file_trim`, though on the Switch a later write over the same memory has replaced its texels.

**Change** (`nxnative/dm/android/gfx_vk_tex.c`, `gfx_vk_image_file.inc`):
1. `wseq` is bumped by every GPU write (`vk_tex_mark_gpu_write`), not only attachment writes, so "drawn over later" holds
   for compute, copies and clears too (`alias_check` gets the same, more exact, order).
2. `image_superseded(im)`: an image linked over the same start (`ovl`) was written after it.
3. `image_file_trim` first drops GPU-written, non-sparse images that are superseded, finished on the GPU and unused for
   `DM_VK_IMAGE_SUPERSEDED_KEEP` presents (live, default 8, 0 = off), the way `evict_overlaps` drops them; saved ones
   free their file range.
4. The texture census reports the superseded bytes.

**Check.** Test app v28: a session from a cold boot with the same still view and two 20 s turns as tn10a, then a turn with the switch off and one on. Compare the Vulkan peak,
the GPU-written images, the swap-out in the first turn and frames on time against tn10a; the picture by the clips' flags.
Docs: switches.md row, game note section.

**Revised after tn11a/tn12a (v28, v29).** The same-start rule dropped 4,653-5,469 images (about 3 GB over a session) and cut
restores from the file (9 against 96 by frame 9,000), but the turn's idle images were mostly at other offsets: v29's full-scan
census found 676 of 905 idle MiB written over later by an image at another start, in pool flags 0x2a1 (a CPU-less virtual
pool), 516 MiB of it visible through the 8 overlap links. `image_superseded` now takes a later write anywhere over the image
(test app v30, session tn13a).
