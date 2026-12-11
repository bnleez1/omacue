# Cue

A voice-aware teleprompter for Omarchy. Cue scrolls smoothly at your speaking pace, pauses automatically when you pause, and switches into a compact webcam-friendly window so your eyes stay near the lens.

## Features

- **Voice Follow**: Listens to your default microphone via PipeWire (`parec`) while prompting, scrolling smoothly as you speak and easing to a halt during pauses. Toggle to steady WPM scrolling anytime with `V`.
- **Script Editor & Markdown**: Write or edit scripts inline (`E`) or open/save `.md` and `.txt` files (`O` / `S`) through the desktop file portal. Headings (`#`, `##`, `###`), bold/italic emphasis, and stage cues like `[PAUSE]` are styled automatically.
- **Reading Guide & Controls**: Eye-line guide band, adjustable pace (60–260 WPM), text size, and reading margins, with live remaining time estimation.
- **Compact Webcam Mode**: Press `C` to shrink into a compact strip you can place right below your camera.
- **Native Omarchy**: Follows the Omarchy theme, Hyprland window rounding, and desktop language live.

## Keyboard Shortcuts

| Key | Action |
| --- | --- |
| `Space` | Start or pause prompting |
| `V` | Toggle Voice Follow / Steady scroll |
| `R` | Reset script to the top |
| `+` / `−` | Adjust speaking pace (WPM) |
| `[` / `]` | Decrease or increase text size |
| `M` | Cycle reading margins |
| `G` | Show or hide the reading guide |
| `C` | Toggle compact webcam mode |
| `↑` / `↓` | Scroll manually |
| `E` / `Esc` | Switch between Prompt and Edit mode |
| `O` / `Ctrl+O` | Open a script file |
| `S` / `Ctrl+S` | Save the current script |
| `Ctrl+Shift+S` | Save script as |
| `Ctrl+N` | Start a new script |
| `?` / `F1` | Show or hide shortcuts |
| `Q` / `Ctrl+Q` | Quit |

## Build and Test

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```
