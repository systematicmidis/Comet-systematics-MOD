# Comet on macOS

This branch is the macOS port of the Systematics MOD build. It builds a `Comet.app` bundle.

## What works

| Area | State |
| --- | --- |
| MIDI loading (plain, `.xz`, archives) | Same loader as Windows, including Fast DeDupe |
| Rendering view and UI | OpenGL 4.1 core, the highest macOS offers |
| Video rendering | Works when `ffmpeg` is installed (`brew install ffmpeg`) |
| Audio | Maestro only (see below) |
| Self-update | Turned off: the releases hold Windows builds |

## What is different from Windows

- **OpenGL 4.1 instead of 4.3.** macOS stopped at 4.1, so the compute shader path (a CPU
  filter in the piano-from-above view) is skipped. Shaders are compiled as GLSL 4.10.
- **No pre-rendered audio.** That engine uses BASS, which has no macOS build here. The
  "Prerendered Audio" choice shows as unsupported. Video renders are therefore silent.
- **No Windows MIDI output.** The realtime engine talks to OmniMIDI, which is a Windows
  driver. On macOS, install [Maestro](https://github.com/systematicmidis/Maestro) and pick the
  Maestro engine in Settings > Audio.
- **No self-update.** Help > Check for Updates reports that this build does not update.

## Download a ready build

Every push to this branch builds the app on GitHub's arm64 macOS runner. The newest
successful run has `Comet-macOS-ARM64.zip` under **Artifacts**:

https://github.com/systematicmidis/Comet-systematics-MOD/actions/workflows/build-macos.yml

Unzip it and move `Comet.app` to Applications. The artifact needs a GitHub sign-in to
download; nothing else on this page does.

## Build it yourself

```sh
brew install cmake ninja pkg-config autoconf automake libtool tbb
git clone --recurse-submodules -b macos-port https://github.com/systematicmidis/Comet-systematics-MOD.git
cd Comet-systematics-MOD
cmake -G Ninja -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build
open build/Comet.app
```

vcpkg builds the libraries on the first run and caches them after that.

## Run a downloaded build

The zip from GitHub Actions is not signed. macOS puts it in quarantine and refuses the first
start. Either right-click the app and choose **Open**, or remove the flag once:

```sh
xattr -dr com.apple.quarantine /Applications/Comet.app
```

Open songs with **File > Open** or drag them onto the window. Double-clicking a `.mid` in
Finder does not hand the file to Comet yet.

## Known gaps for testing

- Playback is silent until Maestro is installed and selected.
- Window title bar and dialogs use the standard macOS look, not the custom Windows one.
- The app has no menu bar entry set; use the in-app menu.
