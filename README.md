# OmaCue

![OmaCue](docs/screenshot.png)

A voice-aware teleprompter built for [Omarchy](https://omarchy.org) (C++ & Qt Quick). OmaCue listens to your microphone locally, advances word by word as you speak, pauses automatically when you stop or go off-script, and snaps into a compact camera-line strip right beneath your webcam.

## Features

- **Word-by-Word Voice Sync**: Optional 100% offline streaming speech recognition (powered by [Vosk](https://alphacephei.com/vosk/)) matches the words you speak to your script, softly dims spoken words, scrolls smoothly to your exact reading line, and waits in place whenever you pause or ad-lib. Without the offline model installed, Voice Follow automatically falls back to real-time spoken-pace tracking.
- **Camera-Line Compact Mode (`C`)**: Floats OmaCue as a narrow `520 × 210` strip snapped flush to the top-center of your active monitor on Hyprland, centers text in a narrow column to prevent left-to-right eye scanning, and auto-hides the top bar while prompting so your gaze stays locked on the lens.
- **Inline Script Editor & Markdown (`E`)**: Write or edit scripts directly in OmaCue, or open and atomically save `.md` and `.txt` files through `xdg-desktop-portal`. Headings (`#`, `##`, `###`), emphasis, and stage cues like `[PAUSE]` are styled automatically.
- **Microphone Picker & Live Meter (`I`)**: Choose any PipeWire / PulseAudio input device and tune voice sensitivity with a live level meter.
- **Native Omarchy Desktop Integration**: Follows your Omarchy theme (light and dark), Hyprland window rounding, and desktop language live, with full right-to-left layout support.

## Requirements

On Omarchy / Arch Linux:

```bash
sudo pacman -S --needed base-devel cmake qt6-base qt6-declarative qt6-svg qt6-wayland pipewire-pulse
```

## Build and Install

```bash
git clone https://github.com/bnleez1/omacue.git
cd omacue
./bin/test
cmake --install build --prefix ~/.local
```

OmaCue will appear in your Omarchy app launcher (`Super + Space`) and can also be launched from a terminal as `omacue [script.md]`.

### Enable Offline Word-by-Word Speech Tracking (Optional)

Run the included setup helper once to install Vosk and the ~40 MB English streaming model into `~/.local/share/omacue/stt/`:

```bash
./bin/setup-stt
```

No API keys or internet access are used while prompting — recognition runs completely locally on CPU.

> **Using OmaCue alongside OBS Studio**: Make sure your microphone in OBS uses **PulseAudio / PipeWire** capture rather than raw **ALSA** capture (which locks the USB audio device exclusively) so PipeWire can share your mic with both OBS and OmaCue at the same time.

## Keyboard Shortcuts

| Key | Action |
| --- | --- |
| `Space` | Start or pause prompting |
| `V` | Toggle Voice Follow / Steady scroll |
| `I` | Open Microphone & sensitivity settings |
| `R` | Reset script to the top |
| `+` / `-` | Adjust target speaking pace (WPM) |
| `[` / `]` | Decrease or increase text size |
| `M` | Cycle reading margins |
| `G` | Show or hide the reading guide |
| `C` | Toggle compact camera-line mode |
| `↑` / `↓` | Scroll manually |
| `E` / `Esc` | Switch between Prompt and Edit mode |
| `O` / `Ctrl+O` | Open a script file |
| `S` / `Ctrl+S` | Save the current script |
| `Ctrl+Shift+S` | Save script as |
| `Ctrl+N` | Start a new script |
| `?` / `F1` | Show or hide shortcuts |
| `Q` / `Ctrl+Q` | Quit |

## Development

```bash
./bin/build      # Compile into build/
./bin/test -V    # Run the full offscreen Qt test suite
```

## License

MIT — see [LICENSE](LICENSE).
