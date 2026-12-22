<div align="center">

<img src="docs/images/tile.png" alt="Ripper" width="270">

# Ripper

**Dig for samples on YouTube, grab them and chop them, all from the MPC's touchscreen.**

A sampler and slicer instrument plugin for Akai MPC standalone hardware, with a Chrome extension that turns YouTube
into the MPC's crate.

[![Release](https://img.shields.io/github/v/release/EMBYMATTHEWS/ripper-mpc?label=download&color=e8204f)](https://github.com/EMBYMATTHEWS/ripper-mpc/releases/latest)
![Platform](https://img.shields.io/badge/runs%20on-MPC%20Live%20II%20%C2%B7%20X%20%C2%B7%20One%20%C2%B7%20Key-2a2a2d)
![Language](https://img.shields.io/badge/C%2B%2B17-realtime%20audio-00599C)
![Licence](https://img.shields.io/badge/licence-MIT-4a4950)

<img src="docs/images/sample-page.png" alt="Ripper's SAMPLE page on the MPC touchscreen: a waveform cut into 16 slices, slice pads and fine controls" width="820">

</div>

## Why I made it

I make beats on an MPC Live II, and most of my digging happens on YouTube. The old routine was: find a record on the
laptop, rip it, convert it, copy it to a card, load it on the MPC, then trim and chop it by hand. By the time the
sample was on the pads, the idea was half gone.

I wanted the MPC to be the place where digging happens: browse videos, hit play, grab the part I like, and have it on
the pads and sliced within seconds, the way Ableton's Simpler works on a laptop. The MPC can't show video or run a web
browser inside a plugin, so Ripper splits the job: YouTube plays in Chrome on the computer, and the MPC becomes its
remote control, speaker and recorder over Wi-Fi.

It's also the first of a set of MPC plugins I'm building, and the one that taught me how the hardware actually works.

## What it does

### On the MPC

- **Browse YouTube from the touchscreen.** The videos on your Chrome tab show up as a list; tap one to open it.
- **Play, pause and seek** from the MPC, and hear YouTube through the MPC's outputs.
- **GRAB** records what is playing (up to 60 s) straight to a WAV on the MPC, named after the video.
- **KEYS mode**: play the sample chromatically across the pads.
- **SLICE mode**: chop the region between S and E into 4, 8 or 16 slices, one per pad, with a waveform that shows
  each slice. **SET PAD 1** moves the slices to whichever pad you hit.
- **CLEAR** unloads a sample, or deletes its file to free up space.

<p align="center">
  <img src="docs/images/youtube-page.png" alt="Ripper's YOUTUBE page: a tappable list of videos, now playing, play/pause, seek bar and a large GRAB button" width="49%">
  <img src="docs/images/clear-dialog.png" alt="The CLEAR dialog over the waveform: Unload, Cancel, Delete file" width="49%">
</p>
<p align="center"><sub>The YOUTUBE page, and CLEAR asking what to do. Screens rendered with the SDK's preview tool.</sub></p>

### In Chrome

<img align="right" src="docs/images/chrome-popup.png" alt="The Ripper Link popup: MPC address, pairing code and Connect this tab" width="220">

**Ripper Link** captures the YouTube tab's sound and streams it to the MPC, sends the MPC the list of videos on the
page, and carries out the MPC's play, seek and open commands. You pair it once with a 6-digit code shown on the MPC.

<br clear="right">

## How it works

```mermaid
flowchart TB
  subgraph Computer
    YT["YouTube tab"] -- "page script:<br>video list, play state" --> EXT["Ripper Link<br>(Chrome extension)"]
    YT -- "tab audio<br>(tabCapture + AudioWorklet)" --> EXT
  end
  subgraph MPC["MPC Live II"]
    NET["Network thread<br>HTTP server, port 7474"] --> RING["Ring buffer<br>300 ms prebuffer"]
    RING --> AUDIO["Audio thread<br>8 voices, slicing"]
    NET -- "titles, position" --> UI["Touchscreen"]
    UI -- "tap, play, grab" --> NET
    DISK["Loader thread<br>WAV files, waveform"] --> AUDIO
  end
  EXT -- "16-bit stereo audio + page info<br>(Wi-Fi, code-protected)" --> NET
  NET -- "commands in each reply" --> EXT
```

- **Realtime-safe audio.** The audio thread never allocates, locks or touches the disk. Samples are loaded on a
  worker thread and handed over with atomics; network audio arrives through a lock-free ring buffer.
- **One protocol, two directions.** Each audio chunk the extension sends is answered with the MPC's latest commands
  (play, seek, open a video), so control needs no second connection.
- **A touchscreen drawn from code.** The MPC can only show fixed pictures bound to parameters, so the waveform is 64
  film-strip bars driven by parameters, and `gen_skin.py` draws every button and page.
- **Built for slow ARM hardware.** Cross-compiled for 32- and 64-bit ARM with Zig; about 0.05 % of a desktop core per
  block in the simulator.

## Tested

| Test | What it covers |
|---|---|
| `tests/test_ripper.cpp` | Playback, slicing, pad learn, clear and delete, waveform data; run under AddressSanitizer, UBSan and ThreadSanitizer |
| `tests/link_test.mjs` + `tests/fake_mpc.cpp` | End to end in real Chromium: pairing, wrong codes, video list, tapping a video, play, seek, grabbing a WAV, dropouts, reconnecting (24 checks) |
| SDK host simulator | Loads the plugin as the MPC does and checks timing, state and parameters |

## Install

1. Download `ripper-<version>-mpc.zip` and `ripper-link-chrome-<version>.zip` from
   [Releases](https://github.com/EMBYMATTHEWS/ripper-mpc/releases/latest).
2. Unzip the plugin into a `VST2 Plugins` folder at the top of an MPC drive. Beside it, make a folder named
   `Ripper Samples` for your WAVs.
3. On the MPC (OS 3.10.1 or later), turn on **Preferences > Enhancements (Beta) > Enable Enhancements and External
   Plugin Support**.
4. In Chrome, open `chrome://extensions`, turn on **Developer mode**, click **Load unpacked** and pick the unzipped
   extension. In its **Details**, set **Site access** to **On all sites**.
5. On the MPC, load Ripper on a track, open the **YOUTUBE** page and tap **TURN ON**. In Chrome, open YouTube, click
   Ripper Link, enter the code and press **Connect this tab**.

Runs on standalone MPCs (Live, Live II, X, One, Key 37/61, Force and newer). It does not run on the MPC Sample.

<details>
<summary><b>Build it yourself</b></summary>

Ripper is built with the [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) (MIT). Clone the
SDK, put this repository at `plugins/Ripper` inside it, and from the SDK folder run:

```bash
python tools/build.py plugins/Ripper
```

After changing the screen design, run `python plugins/Ripper/gen_skin.py` first. Each test file's first lines say how
to run it.

</details>

<details>
<summary><b>Limits</b></summary>

- WAV only (8/16/24/32-bit or float); the first 128 files in `Ripper Samples`, in alphabetical order.
- Files up to 24 MB (about 2 minutes of 16-bit stereo at 44.1 kHz). Grabs are up to 60 s.
- Slices are equal lengths; there is no transient detection yet. Pitch and speed change together.
- Projects store the sample's file name, not its audio, so keep the file.
- The audio stream is unencrypted and meant for a home network; only one Ripper can use the link at a time.
- No looping, filter or envelope yet. CPU use on the MPC itself hasn't been measured.

You are responsible for having the rights to anything you sample.

</details>

## How it was built

Designed and tested by me on my own MPC Live II, written with [Claude Code](https://claude.com/claude-code) as an AI
pair programmer, on top of inMusic's open-source MPC Plugin SDK.

## Licence

MIT, see [LICENSE](LICENSE). "MPC" is a trademark of inMusic Brands, Inc.; Ripper is an independent project, not made
or supported by inMusic. YouTube is a trademark of Google LLC.
