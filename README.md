# Cage: a Wayland kiosk

<img src="https://www.hjdskes.nl/img/projects/cage/cage.svg" alt="Cage's logo" width="150px" align="right">

This is Cage, a Wayland kiosk. A kiosk runs a single, maximized
application.

This README is only relevant for development resources and instructions. For a
description of Cage and installation instructions for end-users, please see
[its project page](https://www.hjdskes.nl/projects/cage) and [the
Wiki](https://github.com/cage-kiosk/cage/wiki/).
See [the man page](./cage.1.scd) for a list of possible environment variables and run options.

## Release signatures

Releases up to version 0.1.4 are signed with [6EBC43B1](http://keys.gnupg.net/pks/lookup?op=vindex&fingerprint=on&search=0x37C445296EBC43B1). Releases from 0.1.5 onwards are signed with
[E88F5E48](https://keys.openpgp.org/search?q=34FF9526CFEF0E97A340E2E40FDE7BE0E88F5E48)
All releases are published on [GitHub](https://github.com/cage-kiosk/cage/releases).

## Building and running Cage

You can build Cage with the [meson](https://mesonbuild.com/) build system. It
requires wayland, wlroots, and xkbcommon to be installed. Optionally, install
scdoc for manual pages. Cage is currently based on branch 0.20 of wlroots.

Simply execute the following steps to build Cage:

```
$ meson setup build
$ meson compile -C build
```

By default, this builds a debug build. To build a release build, use `meson
setup build --buildtype=release`.

Cage comes with compile-time support for XWayland. To enable this, make sure
that your version of wlroots is compiled with this option. Note that you'll
need to have the XWayland binary installed on your system for this to work.

To run an application directly as in original Cage, use
`./build/cage -R -- APPLICATION`. If you run it from
within an existing X11 or Wayland session, it will open in a virtual output as
a window in your existing session. If you run it at a TTY, it'll run with the
KMS+DRM backend. In debug mode (default build type with Meson), press
<kbd>Alt</kbd>+<kbd>Esc</kbd> to quit. For more configuration options, see
[Configuration](https://github.com/cage-kiosk/cage/wiki/Configuration).

Cage is based on the annotated source of tinywl and rootston.

## TTY launcher

The optional Rust launcher uses Ratatui and GIO. Build it with
`cargo build --release --manifest-path launcher/Cargo.toml`, then put
`launcher/target/release/cage-launcher` alongside the Cage executable or on
`PATH`. It needs Rust and the development files for GIO.

Run `cage` directly in the TTY. Tab/Shift+Tab switches Apps, Saved, Recent and
Settings; the discovery tabs retain their own filters and cursor positions.
In Apps, Enter launches the selected app on the primary output. Right Arrow
adds it to the first connected, unoccupied slot in the launch sheet.
Shift+Right picks an output manually. Ctrl+N enters a custom command with the
same keys. On the
sheet, Delete clears a slot, M moves an existing app (swapping if occupied),
and F4 reviews the launch. Ctrl+S in review saves it as a preset; Ctrl+E edits
a saved placement back in the sheet. No preset is needed for a one-off launch.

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

## Bugs

For any bug, please [create an
issue](https://github.com/cage-kiosk/cage/issues/new) on
[GitHub](https://github.com/cage-kiosk/cage).

## License

Please see
[LICENSE](https://github.com/cage-kiosk/cage/blob/master/LICENSE) on
[GitHub](https://github.com/cage-kiosk/cage).

Copyright © 2018-2020 Jente Hidskes <dev@hjdskes.nl>
