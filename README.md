# vsdemake for the Miyoo Mini Plus

An unofficial fan port of [SpikeTheDragon40k/vsdemake](https://github.com/SpikeTheDragon40k/vsdemake),
a demake of an early version (0.2.10) of **Vampire Survivors**.

**You need your own copy of Vampire Survivors on Steam.** This repo has code only: no game files,
no ready-made game data and no downloads of either.

Not affiliated with or endorsed by poncle. Please [buy the full game](https://store.steampowered.com/app/1794680/).

## Disclaimers

- Unofficial fan project, not affiliated with or endorsed by poncle.
- Owning the game and building the data yourself is **not** permission from poncle.
- The original vsdemake author released it for Xbox 360 only, so as not to compete with the game
  where poncle sells it. This Miyoo port is not theirs, and they don't support it.
- No warranty. Use it at your own risk.

## AI usage

This port was made with AI: Claude (Anthropic), through Claude Code, wrote the port code and this README
at my direction. The original project's notes include a guide for an AI agent too.

## What it has

- 2 stages: Mad Forest and Inlaid Library, plus Hyper mode
- 13 characters
- 17 weapons, 9 evolutions, 14 passive items
- Power Up shop, collection, 40 achievements, saves
- Sound and music (taken from your copy)
- Save and quit in the middle of a run

## What it doesn't have

- Anything added to the game after 0.2.10: later stages, characters, weapons, Arcanas, DLC
- Green Acres (it unlocks, but can't be played)
- Title art and an app icon (left out on purpose)

## Install

You need: Steam, [Node.js](https://nodejs.org) 20+, [Zig](https://ziglang.org), and a Miyoo Mini Plus with Onion.

1. In the Steam console (`steam://open/console`), download the supported version:

       download_depot 1794680 1794681 8292959317163221061

2. Make your game data with the original project's tool. Use the folder Steam reports:

       git clone https://github.com/SpikeTheDragon40k/vsdemake
       cd vsdemake
       git checkout e5635c1
       cd patcher
       npm install
       node bin/vspatch.js build "<steam folder>" --out vsdata.vspack

3. In this repo, build the game (in Git Bash on Windows):

       sh build.sh

4. Copy `build/vsdemake` and your `vsdata.vspack` into `sdcard/App/VSDemake`,
   then copy that `VSDemake` folder to `App/` on your SD card.

**Never share `vsdata.vspack`, or a folder that contains it.** It is made from your copy of the game.

## Controls

D-pad: move. A: select. B: back. START: pause. SELECT: frame rate. MENU: save and quit.

## Credits and license

- Vampire Survivors belongs to poncle.
- Engine and patcher: Adriano Inghingolo (SpikeTheDragon40k), MIT license (`LICENSE`).
  The original author targets Xbox 360 only and does not offer a Miyoo version.
- stb_image and stb_vorbis: Sean Barrett. Font: Liberation Mono (`src/core/OFL.txt`).
