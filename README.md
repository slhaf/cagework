# Cagework

**A minimal, application-centric Wayland compositor based on Cage.**

Your applications, your screens. No desktop required.

Cagework extends the simplicity of [Cage](https://github.com/cage-kiosk/cage)
into a lightweight workspace for daily use. Start directly from a TTY, choose
the applications you want to run, and assign each one to its own screen.
Replace applications independently without restarting the rest of the session.
There is no desktop shell or conventional window-management workflow to maintain.

## Features

- **Native Fcitx5 integration:** Wayland text-input-v3 and input-method-v2,
  including an additional connection to an existing Fcitx5 instance.
- **TTY application launcher:** Discover desktop applications, launch custom
  commands, arrange screens, and save reusable application combinations.
- **Independent multi-screen workspaces:** Assign applications to named outputs,
  follow the pointer with keyboard focus, and replace applications independently.
- **Built-in application picker:** Replace a closed application on its screen
  using a Ratatui picker rendered directly into the compositor scene with
  Pango/Cairo font rendering, rather than a separate terminal or GUI process.
- **Session integration:** kmscon handoff, configurable terminal emulators,
  inherited session settings, and optional wallet backend selection.
- **Original kiosk mode:** Direct single-application launch remains available.

## Quick start

Build and start from a TTY:

```sh
meson setup build
meson compile -C build
./build/cage
```

The project is named Cagework; the executable, configuration directories and
existing command-line interface currently retain the `cage` name.

| Shortcut | Action |
| --- | --- |
| Enter | Launch the current combination, or the selected app |
| Right Arrow | Add an application to an available screen |
| Ctrl+S | Save the current application combination |
| Alt+Tab | Cycle between active screens |
| Alt+F4 | Close the application on the current screen |
| Alt+Esc | Exit the session (return to the launcher when started from it) |

Closing one application opens the internal picker on that screen while other
applications continue to run. Escape dismisses the picker; clicking the vacant
assigned screen opens it again. When the last application exits, the TTY launcher
returns. If an application remains running after its last window closes,
Cagework sends SIGTERM to the launched process after a short grace period.

## Project status

Cagework is an early-stage fork tested on Linux with physical dual-screen
kmscon sessions and headless multi-output tests. The launcher uses direct keyboard
input rather than IME composition; ordinary Wayland applications can use Fcitx5.
See [the man page](./cage.1.scd) for inherited options and the sections below
for configuration.

## Building and running

You can build Cagework with the [meson](https://mesonbuild.com/) build system. It
requires wayland, wlroots, xkbcommon, Pango/Cairo, GIO, and Cargo to be installed.
Optionally, install scdoc for manual pages. Cagework is currently based on branch
0.20 of wlroots.

Build with:

```
$ meson setup build
$ meson compile -C build
```

By default, this builds a debug build. To build a release build, use `meson
setup build --buildtype=release`.

Cagework comes with compile-time support for XWayland. To enable this, make sure
that your version of wlroots is compiled with this option. Note that you'll
need to have the XWayland binary installed on your system for this to work.

To run an application directly as in original Cage, use
`./build/cage -R -- APPLICATION`. If you run it from
within an existing X11 or Wayland session, it will open in a virtual output as
a window in your existing session. If you run it at a TTY, it'll run with the
KMS+DRM backend. In debug mode (default build type with Meson), press
<kbd>Alt</kbd>+<kbd>Esc</kbd> to quit. For more configuration options, see
[Configuration](https://github.com/cage-kiosk/cage/wiki/Configuration).

Upstream Cage is based on the annotated source of tinywl and rootston.

## TTY launcher

Meson builds the Rust launcher as a static library and links it into Cage.
When Cage is started without arguments from a TTY, the Cage process calls the
Rust menu directly; there is no separate launcher process for the outer menu.
Cage remains the supervisor and starts a compositor session as its child, so
the menu can return after that session releases the display. Under kmscon the
session child is still handed through `kmscon-launch-gui`.

The `cage-launcher` executable remains as a standalone TTY-menu entry point.
Per-output refill is rendered inside Cage by the same Rust library using
Ratatui and Pango/Cairo font fallback. The Rust picker renders pixels into a
wlroots scene buffer, handles keyboard events, and returns an owned selection
through the C ABI. No picker process, terminal, or IPC is used. CJK display
uses installed fonts; the internal menu accepts direct keyboard input, not
IME composition. Ordinary applications retain Fcitx5 support.

Run `cage` directly in the TTY. Tab/Shift+Tab switches Apps, Saved, Recent and
Settings; the discovery tabs retain their own filters and cursor positions.
In Apps, Enter launches the existing launch sheet directly, or the selected
app on the primary output if the sheet is empty. Right Arrow adds the selected
app to the first connected, unoccupied slot in the launch sheet.
Shift+Right picks an output manually. Ctrl+N enters a custom command with the
same keys. On the
sheet, Delete clears a slot and M moves an existing app (swapping if occupied).
Ctrl+S saves the sheet as a preset; Ctrl+E in a saved combination's review
edits the placement back in the sheet. No preset is needed for a one-off launch.

Settings contains Screens and Session Wallet. The Screens page (F2) edits only the physical left-to-right order
and primary output. Move the selected connector with [ or ], choose the
primary with P, and save with Ctrl+S. F5 refreshes detection. If the selected
primary is unavailable, a plain launch uses the first available output;
explicit assignments still fail before starting if their output is missing.

F3 sets a session-wide wallet preference for launches from the menu.
By default it inherits the existing user session without activating a service.
Explicit KWallet 6 or Secret Service checks and, when needed, asks the existing
user D-Bus to activate that service before launching. Chrome/Chromium gets the
matching backend argument unless its command already names one. Cage never
reads credentials, unlocks your wallet, or changes the login environment.
Only the latest completed launch is kept in Recent. Saved combinations are
kept under `${XDG_STATE_HOME:-$HOME/.local/state}/cage/launcher.json`.

The menu runs before display handoff. Under kmscon it invokes
`kmscon-launch-gui` after selection (set `CAGE_KMSCON=1` to force this).
After the last application exits, it brings you back to the menu. In a
multi-screen session started from the menu, closing one app while others
are still running opens a compact internal picker on that screen. Move
the pointer onto that screen, search, and press Enter
to replace only that app. Esc leaves that screen empty temporarily; click the
empty assigned output to reopen the picker. In multi-output mode keyboard
focus follows the pointer across outputs; moving to an empty output clears
keyboard focus. Alt+F4 closes the application on the current output (normal
window close, or SIGTERM for a command without a mapped window). Alt+Esc
still exits the whole session. Closing the last running app returns to the
outer launcher.
In a dual launch, Cage still refuses to launch either command when an output
is missing. Manual commands such as `cage -- codex --next chromium` are
unchanged.

For scripts that need to target named outputs rather than the quick pair,
use `--route-apps`:

```sh
cage --route-apps -- HDMI-A-1 gui chromium --next eDP-1 terminal codex
```

Repeat the output/mode/command section for any number of outputs.
Only named, assigned outputs are required. If one is missing, no commands
start. Alt+Tab cycles through assigned outputs that have windows.

## Fcitx5

Cage provides Wayland text-input-v3 for applications and input-method-v2 for
input methods. Use `./build/cage -- COMMAND [ARG ...]` to run a command
in a terminal. Before starting the terminal, Cage asks the user D-Bus to
start Fcitx5 if needed and connect it to Cage's Wayland display.
Cage inherits display and proxy settings.
In this mode, Alt+Escape exits Cage even if the terminal is unresponsive;
VT switching is also enabled. `-R` selects the original direct-launch mode. Use
`-- sh -lc '...'` for shell pipelines.

### Selecting a terminal

Cage tries `CAGE_TERMINAL`, the user config, `TERMINAL`, then the first
installed terminal in this order: Kitty, foot, Alacritty. If the explicitly
selected terminal is missing or not executable, Cage reports it before taking
over the display.
`-R` skips terminal selection. The environment variables take one executable
name or path, not a shell command.

Set your persistent choice in `${XDG_CONFIG_HOME:-$HOME/.config}/cage/terminal.conf`:

```ini
terminal=kitty
```

Kitty, foot and Alacritty have built-in launch arguments. You can replace
those arguments or use a different terminal by adding one `terminal_arg=` line
per argument, including the terminal's option that introduces the command.
Values are literal, not shell syntax. For example:

```ini
terminal=/usr/bin/kitty
terminal_arg=-o
terminal_arg=linux_display_server=wayland
terminal_arg=-o
terminal_arg=wayland_enable_ime=yes
terminal_arg=-o
terminal_arg=font_size=14
terminal_arg=-e
```

To connect an already running Fcitx5 to the nested Cage display without Kitty,
run the following from your Wayland desktop, replacing `APPLICATION` with a
native Wayland app that supports text-input-v3:

```sh
./build/cage -R -- sh -c '
  busctl --user --auto-start=no call org.fcitx.Fcitx5 /controller \
    org.fcitx.Fcitx.Controller1 OpenWaylandConnection s "$WAYLAND_DISPLAY"
  exec "$@"
' sh APPLICATION
```

This opens an additional connection to the existing input method; it does not
replace Fcitx5 or change the host desktop configuration.

## Dual-screen mode

Pass two commands separated by `--next` to enter dual-screen mode.
The first command runs in the selected terminal (or directly with `-R`).
The second command runs directly, and windows from its process group land on
the right regardless of startup order:

```sh
./build/cage -O eDP-1,HDMI-A-1 -- codex --next chromium \
  --ozone-platform=wayland --enable-wayland-ime --wayland-text-input-version=3 \
  --user-data-dir="$(mktemp -d)"
```

If an application detaches from its process group, use `-2 RIGHT_APP_ID`
to match the right-side window by its Wayland app ID or XWayland class instead.
An application that hands off to an instance on another desktop cannot place
that existing window inside Cage; for browsers, a separate profile avoids this.

Run `cage --setup-outputs` directly in the TTY, without `kmscon-launch-gui`.
Select the left and right connectors by number. Cage scans connected DRM
outputs and saves the selection in `${XDG_CONFIG_HOME:-$HOME/.config}/cage/outputs.conf`.
You can also edit that file directly:

```ini
left=eDP-1
right=HDMI-A-1
```

The names are output connector names, not graphics device paths. If no
pair is configured, Cage uses the first two active outputs in its logical
layout. If a configured connector isn't active, or fewer than two outputs
are active, Cage exits without starting either command. Single-app mode
is unaffected.
Click a window or press Alt+Tab to switch focus. Closing one command leaves
the other running; Alt+Escape ends the dual session.

## Issues and upstream

Report Cagework-specific issues in this fork's issue tracker if enabled.
For upstream documentation and releases, see the [Cage wiki](https://github.com/cage-kiosk/cage/wiki/)
and [Cage releases](https://github.com/cage-kiosk/cage/releases).
Upstream release signatures apply to upstream releases, not to Cagework builds.

## License

Cagework retains Cage's MIT license. See [LICENSE](./LICENSE).

Copyright © 2018-2020 Jente Hidskes <dev@hjdskes.nl>
