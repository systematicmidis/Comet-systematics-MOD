<h1 align="center">Comet</h1>

<p align="center">
	<strong>A fast &amp; lightweight MIDI player/renderer, spiritually succeeding UMP.</strong>
	<br />
	Systematics MOD
</p>

Comet plays MIDI files and renders them to video. It is built for the awkward end of the format:
black MIDIs with millions or billions of notes, layered files whose tracks repeat tens of thousands
of times, and songs shipped inside 7z, zip, rar, tar, gz, bz2, xz, zst or lz4 archives (including
nested ones). Nothing is ever extracted to disk.

## Playing

- Drag a file onto the window, or use **File > Open**. Archives that hold more than one song ask
  which entry to play.
- **Space** pauses, the arrow keys seek, and `<` / `>` step one tick at a time.
- **File > Load report** shows what the last load measured: parse and decompress time, tracks,
  keys used, repeats that were counted instead of decoded, and how much of the note store the song
  needed. **Copy** puts the same numbers on the clipboard for a bug report.
- Audio runs through OmniMIDI, or through the prerendered engine with a soundfont.

## The MOD tab

The MOD tab is a display-only layer: it changes what the counter and the graph show, never the
notes that are drawn or played.

- **Note multiplier** inflates the counter by any decimal value, including absurd ones kept as
  digit strings (a googol and beyond). **Target** solves the multiplier that lands on a count you
  type, and the page reports how far the counter has actually got towards it.
- **Melody** leaves the first notes of the song at their real count, so a prefix of the counter
  reads like a normal song before the farming starts.
- **Per-track weights** set each note track's own factor, on top of the global multiplier: `0`
  pins a track to 1x, `1` is normal, and up to `1000` farms it harder. The track list shows each
  track's real note count, repeats included. Weights are stored only when they differ from `1`.
- **NPS / polyphony threshold** keeps calm sections realistic: above `0`, a rate is only inflated
  once it climbs past the threshold.
- **Graph** plots the same numbers the counter prints: NPS and polyphony, optionally on separate
  axes, with colours following the theme. History is dropped when the song, weights or multiplier
  change, so old points can never disagree with the counter.
- **Counter source** (MIDI tab) loads a `.CJCMCG` density chart to drive the counter and graph
  instead of the MIDI's own notes. If the chart's timeline does not match the song, Comet says so
  and can stretch the chart onto the song's length.

## Large files

Comet streams a MIDI out of an archive as it decompresses, so a file that expands to more than the
machine's RAM can still be parsed. Tracks that repeat byte-for-byte are decoded once and counted;
when the repeats do not fit, they are merged once and the counter still counts every note the
file holds.
Tracks that differ only in their name are folded together too, but only when the notes cannot all
be materialised, so an ordinary file never merges two real tracks. An archive whose MIDI cannot be
decompressed in memory is refused before anything is decoded.

## Rendering

**File > Render** writes the current renderer to an MP4 at a chosen size, FPS and range, or renders
a whole queue of files. A full-length render of a fully loaded song is limited by decode and note
counts, not by the renderer.

## Building

Comet is a CMake project (C++20, vcpkg for dependencies).

### Windows

Use MSVC. Configure with a preset from `CMakePresets.json` (`x64-release`); this working copy is
built in `out/build/opt-release`.

### macOS

The macOS build makes a `Comet.app` bundle. It needs macOS 14 or newer on Apple silicon.

```sh
brew install cmake ninja pkg-config autoconf automake libtool tbb
git clone --recurse-submodules -b macos-port https://github.com/systematicmidis/Comet-systematics-MOD.git
cd Comet-systematics-MOD
cmake -G Ninja -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build
open build/Comet.app
```

vcpkg builds the libraries on the first run and caches them after that. Video rendering also needs
`ffmpeg` (`brew install ffmpeg`). The app is not signed, so macOS blocks the first start. Double-click `Comet.app` once, click
**Done**, then open System Settings > Privacy & Security and click **Open Anyway**. Control-click
and **Open** no longer works on macOS 15 and later. [MACOS.md](MACOS.md) has the full steps.

## Licence

See `LICENSE.txt`.
