# vsdemake on the Miyoo Mini Plus

An unofficial port of [vsdemake](https://github.com/SpikeTheDragon40k/vsdemake), a fan demake of an early version (0.2.10) of **Vampire Survivors**.

![The menu, a level up, Mad Forest and Inlaid Library](docs/screenshots.png)

**You need your own copy of Vampire Survivors on Steam.** There are no game files here, and no downloads of them.
Please [buy the full game](https://store.steampowered.com/app/1794680/).

2 stages, 13 characters, 17 weapons, 9 evolutions, 40 achievements, sound and saves.

## Get it going

You need Steam, [Node.js](https://nodejs.org) 20 or newer, [Zig](https://ziglang.org), Git, and a Miyoo Mini Plus with Onion.

**1. Download the old version** in the Steam console (`steam://open/console`):

```
download_depot 1794680 1794681 8292959317163221061
```

**2. Make your game data** with the original project's tool, from the folder Steam names:

```
git clone https://github.com/SpikeTheDragon40k/vsdemake
cd vsdemake
git checkout e5635c1
cd patcher
npm install
node bin/vspatch.js build "<steam folder>" --out vsdata.vspack
```

**3. Build the game**, in this repository (in Git Bash on Windows):

```
sh build.sh
```

**4. Copy** `build/vsdemake` and your `vsdata.vspack` into `sdcard/App/VSDemake`, then copy that `VSDemake` folder to `App` on your SD card.

**Never share `vsdata.vspack`, or a folder with it inside.** It is made from your copy of the game.

## Buttons

D-pad: move. A: select. B: back. Start: pause. Select: frame rate. Menu: save and quit.

## Good to know

- Unofficial fan project, not affiliated with or endorsed by poncle.
- Owning the game and building the data yourself is **not** permission from poncle.
- The original vsdemake author released it for Xbox 360 only, so as not to compete with the game
  where poncle sells it. This Miyoo port is not theirs, and they don't support it.
- No warranty. Use it at your own risk.
- Nothing added to the game after 0.2.10 is in it, and Green Acres can't be played.
- Made with AI: Claude (Anthropic), through Claude Code, wrote the port code and this README at my direction.

## Credits and license

- Vampire Survivors belongs to poncle.
- Engine and patcher: Adriano Inghingolo (SpikeTheDragon40k), MIT license (`LICENSE`).
  The original author targets Xbox 360 only and does not offer a Miyoo version.
- stb_image and stb_vorbis: Sean Barrett. Font: Liberation Mono (`src/core/OFL.txt`).
