# Visual Timer

A lightweight, native **Windows-only** visual countdown timer (C++ / Win32 / GDI+) built to make elapsed and remaining time *physically visible*. Inspired by analog Time Timer clocks and designed specifically for ADHD time awareness ("time blindness").

Single portable `.exe` (~320 KB) — no installer, no external runtime dependencies, no registry clutter.

---

## Download

Grab the latest standalone `VisualTimer.exe` from the **[GitHub Releases](https://github.com/shashika-mora/VisualTimer/releases/latest)** page and double-click to run.

> **Windows SmartScreen note:** Because this is a free, unsigned open-source `.exe`, Windows SmartScreen may show *"Windows protected your PC"* on first launch. Click **More info → Run anyway**, or build it yourself from source using `./build.ps1` (every release binary is also reproducibly built by [GitHub Actions](.github/workflows/release.yml)).

---

## Features

- **Shrinking Color Wedge Dial**: Remaining time is shown as a colored sector from `0` clockwise to your chosen minute mark that shrinks counter-clockwise back toward `0`, turning abstract time into immediate spatial area without mental subtraction.
- **Borderless Focus Mode (Clock-Only)**:
  - As soon as the timer starts, all outer UI elements and window borders disappear, leaving **only a smooth, anti-aliased round clock dial** with a subtle drop shadow floating on screen.
  - **Hover to Reveal**: Move your mouse over the clock disc to reveal the digital countdown (`mm:ss`), elapsed status, and the **PAUSE** button. Move away and they hide again.
  - **Drag, Resize & Opacity**: Click and drag anywhere on the round clock to place it in your favorite corner (position is remembered across sessions). Scroll the mouse wheel over the clock to resize it (`140–420 px`), hold `Ctrl` + scroll to adjust opacity, or **right-click** the clock for size, opacity, and timer controls.
  - **Pause to Restore**: Click **PAUSE** (or press `Space`) to immediately restore the full application window and controls.
- **Presets & Adjustable Custom Time (1–60 min)**:
  - Quick presets: `5`, `10`, `15`, `25`, `30`, `45`, `60` minutes.
  - **Custom Slot** at the end of the preset row (defaults to `50` min, adjustable from `1` to `60` min):
    - Click or hold `−` / `+` (auto-repeats; hold `Shift` for `±5` min steps).
    - Scroll the mouse wheel over the custom slot (`Ctrl`/`Shift` + wheel = `±5` min).
    - Click the custom number button (or press `C`) to start the custom countdown immediately.
  - You can also click & drag directly on the dial face, scroll the mouse wheel on the dial, or use `Up`/`Down` arrow keys (up to 180 min; durations over 60 min auto-scale on the dial so the wedge always moves visibly).
- **Overtime Tracking**: When time runs out, an amber wedge grows clockwise and the counter tracks `+mm:ss` overtime so hyperfocus overruns stay visible. In Focus Mode, a compact `+mm:ss` pill sits at the center so the growing amber wedge remains clearly visible around it.
- **Always on Top / Background**: Toggle **On top** to keep the clock floating above all windows, or run it as a normal background window / hidden in the system tray.
- **Step-Down Warnings & Periodic Check-Ins**:
  - Gentle heads-up notifications at **5 minutes** and **1 minute** remaining to ease task transitions.
  - Optional **Check-in** nudges every `5m`, `10m`, `15m`, or `30m` ("10 min elapsed, 15 min left").
  - Repeating **Overtime** reminders every 2 minutes past zero.
- **Gentle Chime Audio & Dynamic System Tray**:
  - Built-in synthesized soft bell/marimba chimes in memory (zero audio files, no harsh PC speaker beeps; stops immediately when you Pause, Reset, or Mute).
  - Live **dynamic system tray icon** showing the actual remaining wedge at a glance, plus Windows toast notifications featuring Visual Timer's own clock icon.
- **Themes, Per-Monitor DPI & Portable Persistence**:
  - **Dark** and **Light** themes with matching Windows DWM title bar and border styling (clean window chrome without minimize/maximize clutter).
  - **6 Accent Colors** (Red, Orange, Blue, Green, Purple, Pink) and **Dial Scale** (`60 min` vs. proportional `fit`).
  - Per-Monitor DPI V2 aware for crisp rendering across mixed-DPI monitors.
  - Saves settings and window/clock positions in `VisualTimer.ini` next to the `.exe` (automatically falls back to `%APPDATA%\VisualTimer\VisualTimer.ini` if run from a read-only folder).

---

## Keyboard & Mouse Shortcuts

| Input | Action |
| :--- | :--- |
| `Space` | Start / Pause / Resume timer (toggles Focus Mode) |
| `C` | Start timer with the Custom (`1–60` min) slot value |
| `R` | Reset timer and return to normal window |
| `Up` / `Down` | Adjust duration by `±1` min (`Ctrl` + `Up`/`Down` = `±5` min) |
| `Mouse Wheel` (Normal) | Adjust duration on dial, or adjust `1–60` range over the Custom slot |
| `Mouse Wheel` (Focus) | Resize floating round clock (`Ctrl` + wheel adjusts opacity) |
| `Right-Click` (Focus) | Quick menu (Pause, Reset, Always on top, Clock size, Opacity, Hide, Quit) |
| `D` | Toggle Dark / Light theme |
| `P` | Toggle Always on Top (`On top`) |
| `M` | Toggle Sound (`Mute`) |
| `Tray Icon` | Left-click to Show/Bring to front/Hide; Right-click for quick menu |

---

## Building from Source

Requires MinGW-w64 `g++` and `windres` (e.g., via MSYS2 `ucrt64` or `mingw64`):

```powershell
./build.ps1
```

This ensures the multi-size application icon (`res/app.ico`) exists, compiles the Windows resource file (`res/app.rc`), and links a single standalone static executable at `build\VisualTimer.exe`.

---

## GitHub Release Packaging

To build the release binary and publish a versioned GitHub release:

```powershell
./release.ps1 -Version v1.1.0
```

Alternatively, simply push a `v*` tag (`git tag v1.1.0 && git push origin main --tags`) and [GitHub Actions](.github/workflows/release.yml) will automatically compile and publish the release artifacts.

---

## Why This Design? (ADHD & Time Blindness Research)

1. **Time Perception Deficits in ADHD**: Meta-analyses across the lifespan (pooling 800+ effect sizes) demonstrate consistent moderate-to-large impairments in temporal perception and duration discrimination (g ≈ 0.40–0.69), heavily moderated by working memory load.
2. **Delay Aversion & Myopia to the Future**: Rooted in Russell Barkley's model of ADHD as a disorder of self-regulation across time, deadlines that are not immediate ("now") carry weak motivational salience, while hyperfocus can erase awareness of passing hours.
3. **Externalizing Time**: Because internal time tracking relies on taxed working memory, "trying harder to watch the clock" reliably fails. Clinical strategies emphasize **externalizing time** into physical space:
   - **Spatial Representation**: A shrinking colored wedge bypasses digit-subtraction and lets the visual cortex perceive remaining time at a glance.
   - **Minimal Visual Clutter (Focus Mode)**: Hiding buttons and borders while running prevents UI distraction while keeping the analog time wedge anchored in peripheral vision.
   - **Sensory-Friendly Transition Buffering**: Gentle chime tones and step-down warnings (5 min, 1 min) prevent the jarring "alarm shock" of sudden task switching.
   - **Calibration (Elapsed vs. Planned & Overtime)**: Displaying elapsed time alongside overtime helps calibrate the *planning fallacy* (chronic underestimation of how long tasks take).

*Note: This tool is a productivity and time-awareness aid, not a medical device.*

---

## License

[MIT License](LICENSE)
