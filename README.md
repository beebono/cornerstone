# Cornerstone

An always-on touch control center for the bottom screen of dual-screen handhelds running
[ROCKNIX](https://rocknix.org). It sits on the lower panel in EmulationStation and during single-screen
games, gives way when a game wants that panel for itself, and carries a small drawer of apps.

<p align="center"><img src="docs/images/home.png" alt="Home screen: clock, metrics, brightness and volume sliders, performance options" width="41%"></p>

## What it does

**Home screen**

- Brightness for both panels (linkable), volume.
- CPU and GPU governor and fan profile, using ROCKNIX's own helpers. Changes persist.
- Live CPU load, frequencies, temperatures and battery.
- Idle dimming: dims the panel after a while, down to off if you like, and wakes on touch.
- Themes: Graphite, OLED and Light.

**App drawer** (the Apps button at the bottom centre)

| App        | What it is                                                                 |
|------------|----------------------------------------------------------------------------|
| Calculator | A plain calculator.                                                        |
| Notes      | Typed notes, saved per game while one is running.                          |
| Sketch     | A drawing pad, saved per game.                                             |
| Reader     | The running game's manual, map and images, with a file browser as fallback. |
| Music      | Plays the library in `/storage/roms/music`, with shuffle and repeat.       |
| YouTube    | Search and playback through yt-dlp and mpv.                                |
| Keyboard   | A touch keyboard that types into the focused window on the top screen.     |
| *your own* | Anything you drop into `/storage/.config/cornerstone/apps/`, see below.    |

<p align="center"><img src="docs/images/app-drawer.png" alt="The app drawer" width="41%"></p>

<table><tr>
<td width="33%"><img src="docs/images/keyboard.png" alt="Keyboard"><br><sub>Keyboard</sub></td>
<td width="33%"><img src="docs/images/reader.png" alt="Reader"><br><sub>Reader</sub></td>
<td width="33%"><img src="docs/images/music.png" alt="Music"><br><sub>Music</sub></td>
</tr></table>

<table><tr>
<td width="33%"><img src="docs/images/yt-initial.png" alt="YouTube"><br><sub>YouTube</sub></td>
<td width="33%"><img src="docs/images/yt-search.png" alt="Search results"><br><sub>Search results</sub></td>
<td width="33%"><img src="docs/images/yt-video.png" alt="Playback"><br><sub>Playback</sub></td>
</tr></table>

**Staying out of the way**

When a game puts a window over Cornerstone's panel (melonDS, Azahar, dsperate, drastic, a
spanned vertical arcade game, Lowerdeck), Cornerstone notices through KWin's window list. It
stops music and YouTube, closes the open app, restores the backlight and stops drawing until the
panel is free again.

## Your own apps

A drawer app is a folder with an `app.ini`:

```ini
name=Terminal
exec=foot --app-id=rocknix-bottom-app
```

Copy the folder to `/storage/.config/cornerstone/apps/`. The drawer rescans every time it opens, so there
is nothing to restart. User apps follow the built-in ones, sorted by name; past nine tiles the last tile
becomes "More..." and turns the page.

| Key    | Meaning                                                              |
|--------|----------------------------------------------------------------------|
| `name` | The label on the tile.                                               |
| `exec` | Run by `/bin/sh -c` from the app's folder, so a command or a script kept next to `app.ini` both work. One line, 511 characters at most. |

### What the app is given

The app gets the whole bottom screen, with Cornerstone's Back button laid over it like a notch at the
middle of the bottom edge. These are set in its environment:

| Variable                                      | Value                                                     |
|-----------------------------------------------|-----------------------------------------------------------|
| `BOTTOM_WIDTH`, `BOTTOM_HEIGHT`               | The bottom screen, in pixels.                             |
| `BOTTOM_NOTCH_WIDTH`, `BOTTOM_NOTCH_HEIGHT`   | What the Back button hides, counted up from the bottom edge, at the middle. |
| `SDL_VIDEO_WAYLAND_WMCLASS`, `SDL_VIDEO_X11_WMCLASS`, `SDL_APP_ID` | `rocknix-bottom-app`, the window class that sends a window to the bottom screen. SDL programs get it automatically. |

### The contract

- **The window class must be `rocknix-bottom-app`.** SDL programs get it from the environment. Anything
  else has to be told in `exec`: `foot --app-id=rocknix-bottom-app`, `mpv --wayland-app-id=rocknix-bottom-app`.
  Toolkits that can't be told (Qt, for now) can't be used.
- **Touch only.** The app takes touch; the controller stays with the game. Cornerstone unsets
  `SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS` and runs no gptokeyb.
- **Run in the foreground** and don't change governors or kill processes by name.
- **Back closes it.** The app runs in its own systemd scope, which is stopped, ending its whole process
  tree. An app that ends by itself returns the drawer to the grid.
- One user app runs at a time. The panel doesn't dim while one is open, since touches go to its window.

### Examples

Each folder is complete; copy it as it is.

| Folder                              | Shows                                                                                      |
|-------------------------------------|--------------------------------------------------------------------------------------------|
| [examples/terminal](examples/terminal) | The smallest app: one line of `exec`, and the commented reference for everything above. |
| [examples/monitor](examples/monitor)   | `htop` in foot. `BOTTOM_WIDTH` picks the font size so 90 columns span the screen, and `BOTTOM_NOTCH_HEIGHT` pads the text clear of the Back button. |
| [examples/photos](examples/photos)     | A tap-through slideshow in mpv. `BOTTOM_NOTCH_HEIGHT` over `BOTTOM_HEIGHT` becomes mpv's bottom margin, so pictures end above the Back button. |

The pattern in both script examples is the one to copy: put the logic in a `run.sh` next to `app.ini`,
call it with `exec=sh ./run.sh` (which doesn't depend on the executable bit surviving the copy), and
`exec` the real program at the end so the scope tracks the right process.

<p align="center"><img src="docs/images/example-monitor.png" alt="The Monitor example" width="41%"></p>

## Building

```sh
make                    # needs sdl2, SDL2_ttf, SDL2_image and pkg-config
make ASAN=1             # with AddressSanitizer and UBSan
make PLASMA_WM_XML=     # without the KWin window list; Cornerstone then never counts as covered
```

The window list needs `wayland-client` and `wayland-scanner`. The protocol is vendored in
[protocols/](protocols).

## Configuration

Cornerstone is meant to be started by ROCKNIX when `rocknix.bottomscreen.type` includes the Control
Center, with KWin rules that keep its window below others and out of focus. See [plan.md](plan.md) for
how that fits together and why.

| Variable              | Effect                                                          |
|-----------------------|-----------------------------------------------------------------|
| `CORNERSTONE_FONT`    | A TTF file, for when none of the usual ones is installed.       |
| `CORNERSTONE_THEME`   | Theme name; wins over the saved choice.                         |
| `CORNERSTONE_HELPER`  | Path to `cornerstone-helper`, the script that applies changes through ROCKNIX's tools. |
| `CORNERSTONE_SYSROOT` | Prefix for sysfs and config paths, so the host build can run against a fake tree. |

State lives under `/storage/.config/cornerstone/`: `apps/`, `notes/`, `sketches/`, `reader/` and `bin/`
(the yt-dlp that the YouTube app downloads and updates).

## License

GPL-2.0-or-later.
