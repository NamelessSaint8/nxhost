# Metal Gear & Metal Gear 2: Solid Snake (Master Collection Version)

## Android 1.1.1

Both MSX2 games are in program 1 (`010083801AA14001`) of application `010083801AA14000`. Program 0 is only the collection's launcher: a port of it opens, but it cannot start the games. The launcher tells program 1 which game to run with `-mgst mg1` or `-mgst mg2`. The profile supplies the English launch argument for Metal Gear.

On the Lenovo Legion Y700 TB323FU, a new game of each reached controllable play in English on 2026-12-30.

| Game | Scene | Displayed FPS | Longest gap |
| --- | --- | ---: | ---: |
| Metal Gear | First rooms, 28 seconds of walking | 59.89 | 66.67 ms |
| Metal Gear 2: Solid Snake | First screens up to an alert, 26 seconds | 60.00 | 16.67 ms |

Saving, later areas and sound are not checked.

## Build both games

Use a folder with the collection cartridge dump. The recipe takes the 1.1.1 update in it (`v131072`, main build ID `6DFC1FDCC7A16A8CDF02D5CAE6182528`). The tested builds were made on a Mac with Apple silicon.

```sh
python -m porter port "$inputs" --keys "$keys" --out "$out/Metal Gear" \
  --recipe 010083801AA14001 --app-name 'Metal Gear'
```

Metal Gear 2 is the same build as a second app, with its own package and saves. Change the game in its data pack before you install it.

```sh
python -m porter port "$inputs" --keys "$keys" --out "$out/Metal Gear 2" \
  --recipe 010083801AA14001 --app-name 'Metal Gear 2 Solid Snake' --package org.nx2a.metalgear2
perl -pi -e 's/-mgst mg1/-mgst mg2/' "$out/Metal Gear 2/MetalGear2SolidSnake-p1-data/env.txt"
```

The three Metal Gear Solid games of the collection have [their own recipe](../0100C1301A9C2000/README.md#build-all-three-games).
