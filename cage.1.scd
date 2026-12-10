cage(1)

# NAME

cage - a Wayland kiosk compositor

# SYNOPSIS

*cage* [options...] [--] [_application_...]

# DESCRIPTION

Cage runs a maximized application. Separate two commands with *--next* to
open them on separate outputs. The second command runs directly and its
windows go on the right. Alt+Tab switches sides.
By default Cage starts the command in a terminal. It checks _CAGE_TERMINAL_,
the user's terminal.conf, _TERMINAL_, then installed Kitty, foot and Alacritty.
It uses the user D-Bus to start or connect Fcitx5 and enables VT switching.
Alt+Escape exits Cage even if the terminal is unresponsive.
Use *-R* to start the application directly.

# OPTIONS

*-d*
	Don't draw client side decorations when possible.

*-D*
	Enable debug logging.

*-h*
	Show the help message.

*-m* <mode>
	Set the multi-monitor behavior. Supported modes are:
	*last* Cage uses only the last connected monitor.
	*extend* Cage extends the display across all connected monitors.

*-s*
	Allow VT switching

*-R*
	Run the application directly without starting a terminal, as in
	original Cage. Use *-s* to enable VT switching in this mode.

*-2* <right-app-id>
	With *--next*, override automatic routing: the specified Wayland app
	ID or XWayland class goes on the right.

*-O* <left,right>
	Set the output names for dual mode, overriding *cage/outputs.conf*.
	Dual mode refuses to start either command if the configured pair, or
	two active outputs when no pair is configured, is unavailable.

*--setup-outputs*
	Run on its own in a TTY. Scan connected DRM outputs and choose both
	sides by number to save *cage/outputs.conf*.

*--route-apps*
	After *--*, give one or more sections *OUTPUT gui|terminal COMMAND*,
	separated by *--next*. Every assigned output must be active before
	any applications start. Unassigned outputs are not required.

*-v*
	Show the version number and exit.

# ENVIRONMENT

_CAGE_TERMINAL_
	Override the terminal used for this run. Pass one executable name or path,
	not a shell command. _TERMINAL_ is the lower-priority desktop preference.

_XDG_CONFIG_HOME_
	Look for *cage/terminal.conf* and *cage/outputs.conf* here, or in
	*$HOME/.config* if unset.

_DISPLAY_
	If compiled with Xwayland support, this will be set to the name of the
	X display used for Xwayland. Otherwise, probe the X11 backend.

_WAYLAND_DISPLAY_
	Specifies the name of the Wayland display that Cage is running on.

_XCURSOR_PATH_
	Directory where cursors are located.

_XCURSOR_SIZE_
	Specifies the configured cursor size.

_XCURSOR_THEME_
	Specifies the configured cursor theme.

_XKB_DEFAULT_RULES_, _XKB_DEFAULT_MODEL_, _XKB_DEFAULT_LAYOUT_,
_XKB_DEFAULT_VARIANT_, _XKB_DEFAULT_OPTIONS_
	Configures the xkb keyboard settings. See *xkeyboard-config*(7).

# SEE ALSO

*xkeyboard-config(7)*

# BUGS

Report bugs at https://github.com/cage-kiosk/cage

# AUTHORS

Jente Hidskes <dev@hjdskes.nl>
