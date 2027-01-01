---
quick_id: 261231-rcp
status: complete
date: 2026-12-31
---

# Rebuild recipes for the installed games that have none

Every build below was made from the dump and compared, file by file, with the port installed on the Legion Y700. `mods/build_src.sha256` stamps the rewriter's version and always differs.

| Game | How to build | Same as installed |
|---|---|---|
| Super Mario Galaxy | `--recipe 010099C022B96000` | everything |
| Super Mario Galaxy 2 | `--recipe 0100FD8022DAA000` | everything but a `DM_CTL` test line; the installed app has the package name `org.nx2a.supermariogalaxy2.test` |
| Metal Gear 2 | `--recipe 010083801AA14001`, launch word `mg2` | everything |
| Kingdom Hearts Final Mix | command in the profile's README | everything; needs program 0's image and two `.spv` files of an earlier build |
| Luigi's Mansion 2 HD | `recipes/luigis-mansion-2` | everything but `shaders.dmsv`; the tools of `d2fdbcc6` make the installed one exactly |
| Star Fox | `recipes/star-fox` | everything but `shaders.dmsv` (tools of `f78e3958`) and a `DM_CTL` test line |
| Ni no Kuni | `recipes/ni-no-kuni` | everything; needs the `shaders.dmsv` of an earlier build |
| Bravely Default II | `porter port --experimental --debug`, no profile | everything but `shaders.dmsv` and a `DM_CTL` test line |

- Porter: the catalog flag `experimental` selects the direct Vulkan bridge, as `--experimental` does.
- Luigi's Mansion 2: `movie_shaders.py` runs the game's own compiler in Unicorn and remakes the three movie shaders byte for byte, so no capture from a device is needed. Two of the splitter's shader pairs were corrected by hand.
- Not verified: the rebuilt Star Fox, Luigi's Mansion 2 and Bravely Default II have not been played with today's shader files. The scripts ran on macOS with an Apple M4 Max only.
- Not in this task: The Witcher 3 (a test of one scene, no port); Ocarina of Time, Mario Kart World and Tears of the Kingdom (installed changes that are not in the project).
