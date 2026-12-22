# Ripper

A sample player for Akai MPC standalone hardware, by embymatthews. Version 1.2.1 is a test build.

## Download

Get `ripper-<version>-mpc.zip` (the plugin) and `ripper-link-chrome-<version>.zip` (the Chrome extension) from the
Releases page. Needs MPC OS 3.10.1 or later on a standalone MPC; it does not run on the MPC Sample.

## Use

1. Copy the plugin folder into `VST2 Plugins` at the top of a USB drive, SD card or internal drive.
2. On the **same drive**, beside `VST2 Plugins`, make a folder named `Ripper Samples` and put WAV files in it.
3. On the MPC (OS 3.10.1 or later), turn on Preferences > Enhancements (Beta) > Enable Enhancements and
   External Plugin Support.
4. Load Ripper on a track and choose a file with the arrows at the top of the SAMPLE page.

KEYS plays the sample at different pitches (note 60, C3, is the original). SLICE splits the part between S and E into 4, 8
or 16 equal pieces, one per pad; a slice plays to its end, and starting one stops the last. If slice 1 is on the wrong
pad, tap SET PAD 1 and hit the pad you want.

CLEAR asks what to do: UNLOAD empties the pads and keeps the file; DELETE FILE erases it for good.

"No samples" at the top of the page, with a plain tone from the pads, means the folder was not found or is empty.

## YouTube page

YouTube runs in Chrome on a computer on the same network; the MPC controls it, plays its sound and samples it.
There is no video on the MPC: plugin screens can only show text, controls and fixed pictures.

1. In Chrome, open `chrome://extensions`, turn on Developer mode, choose Load unpacked, pick `chrome-extension/`.
2. On the MPC, open Ripper's YOUTUBE page and turn YouTube on. Status shows a 6-digit code.
3. In Chrome, open a YouTube tab, search, click the Ripper Link icon, enter the code, and Connect.
4. On the MPC: tap a video to open it. Tap GRAB when your part starts and again when it ends (60 s at most). The grab is
   saved to `Ripper Samples` and selected on the SAMPLE page.

While YouTube is on, Ripper listens on port 7474 of the local network and refuses anyone without the code. The sound
travels unencrypted. Only one Ripper at a time can use it. You are responsible for the rights to what you sample.

## Screen

`gen_skin.py` draws the two pages into `skins/`. Edit that file, not the output.

## Building

Ripper is built with the [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) (MIT). Clone
the SDK, put this repository at `plugins/Ripper` inside it, and from the SDK folder run `python tools/build.py
plugins/Ripper`.

## Tests

`tests/test_ripper.cpp` (sample playback) and `tests/link_test.mjs` with `tests/fake_mpc.cpp` (the YouTube path with a
mock YouTube page); each file's first lines say how to run it.

## Limits


- WAV only (8/16/24/32-bit or float). The first 128 files, in alphabetical order; subfolders are ignored.
- Only the first 24 MB of a file is loaded: about 2 minutes of 16-bit stereo at 44.1 kHz.
- New files appear the next time the plugin is loaded.
- Projects store the file's name, not its audio. Keep the file, or the plugin shows "File missing".
- Pitch and speed change together. 8 voices. No looping, filter or envelope controls yet.
- CPU use on MPC hardware has not been measured.
- Does not run on the MPC Sample (it loads effects only).

## Licence

MIT, see `LICENSE`. "MPC" is a trademark of inMusic Brands, Inc.; this is an independent plugin, not made or supported
by inMusic.
