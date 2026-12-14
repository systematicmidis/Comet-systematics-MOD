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

The newest build is a pre-release on GitHub. The download needs no sign-in:

https://github.com/systematicmidis/Comet-systematics-MOD/releases/tag/macos-port-preview-1

Pick `Comet-macOS-ARM64.zip` under **Assets**. It runs on Apple silicon (M1 or later) and
needs macOS 14 or newer. Every push to this branch also builds the app on GitHub's arm64
runner; that copy sits under **Artifacts**, which needs a sign-in.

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

The zip is not signed, so macOS blocks the first start. Control-click and **Open** does not
work: Apple removed that shortcut in macOS 15. Use the Settings route once:

1. Unzip the download with Finder, then move `Comet.app` to Applications.
2. Double-click `Comet.app`. Click **Done** on the warning, not **Move to Trash**.
3. Open the Apple menu, then **System Settings**, then **Privacy & Security**.
4. Scroll to **Security**, click **Open Anyway** next to the Comet message.
5. Enter your Mac password, then click **Open**.

The button appears only after a blocked start, and it stays for about one hour. If it is
missing, start the app again and return to that pane. After this, a normal double-click
opens Comet.

If macOS says the app **is damaged**, the unzip lost its signature. Run this once, then
start the app again:

```sh
xattr -dr com.apple.quarantine /Applications/Comet.app
```

Open songs with **File > Open** or drag them onto the window. Double-clicking a `.mid` in
Finder does not hand the file to Comet yet.

## Known gaps for testing

- Playback is silent until Maestro is installed and selected.
- Window title bar and dialogs use the standard macOS look, not the custom Windows one.
- The app has no menu bar entry set; use the in-app menu.
