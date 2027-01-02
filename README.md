# stack-theme

The colour theme of the Stack desktop: a theme file format, a library that
reads it, and a command-line tool.

![The theme dialog: the themes on the left, and for Stack Dark, the one in use, its colours, terminal colours and background](docs/screenshot.png)

A theme has a few **primary** colours (frame, base, text, accent, danger,
warning and the 16 terminal colours) and **derived** colours, each a formula
over the others:

```
name "Ocean";
extends "stack-dark";

primary {
    accent = #2a9d8f;
    frame  = #2f3a3d;
}

derived {
    step         = 6%;
    accent-hover = lighten(accent, step);
}
```

A key the theme doesn't set keeps the formula of the theme it extends,
evaluated with *this* theme's colours, so one new accent gives matching hover,
selection and focus colours. The syntax is in [`stack-theme.abnf`](stack-theme.abnf),
the design in [`PLAN.md`](PLAN.md), and sample themes in [`examples/`](examples).

## Files

| Path | |
|---|---|
| `~/.stack/themes/*.stack-theme` | your themes |
| `~/.stack/themes/default.stack-theme` | link to the theme in use |
| `/usr/share/stack-theme/*.stack-theme` | predefined: Stack Dark, Stack Light, Stack Dark Green |

## The tool

    stack-theme list              # themes; * marks the one in use
    stack-theme set stack-light   # use a theme (an id from list, or a file)
    stack-theme check FILE...     # syntax errors and warnings
    stack-theme dump [FILE]       # every colour of a theme
    stack-theme css [FILE]        # the same as CSS custom properties
    stack-theme dialog            # the theme dialog
    stack-theme session           # swaybg and labwc follow the theme

Programs using the library follow a change of theme at once.

`stack-theme session` is meant for labwc's autostart, in place of swaybg (the
Stack session's autostart does this). It runs swaybg with the theme's
background, and writes labwc's window colours to
`~/.local/share/themes/Stack/openbox-3/themerc`, linking the button images of
`/usr/share/themes/Stack`, then runs `labwc --reconfigure`. It does both
again on every change of theme, starting the new swaybg before stopping the
old one. It also sets the desktop's light or dark preference
(`org.gnome.desktop.interface color-scheme`, `prefer-dark` or
`prefer-light`) to match the theme, so other GTK and libadwaita apps switch
along. libadwaita apps read it through xdg-desktop-portal, so they need a
portal with a Settings backend, such as xdg-desktop-portal-gtk. When the login
screen may show your theme, it also gives files new in `~/.stack/themes` and
`~/.stack/backgrounds` that access.

## The library

```c
#include <stack-theme.h>      /* pkg-config stacktheme */

StackTheme *t = stack_theme_open(on_change, data);
gtk_style_context_add_provider_for_display(display, stack_theme_css_provider(t),
                                           GTK_STYLE_PROVIDER_PRIORITY_APPLICATION - 1);
/* CSS: color: var(--st-text); background: var(--st-frame); font-size: var(--st-size-body); */
const StackThemeColor *c = stack_theme_colors(t);   /* c[STACK_THEME_ACCENT] ... */
```

A program that should also work without stack-theme installed can copy
`client/stack-theme-client.h` and `client/stack-theme-defaults.h` instead of
linking: they load the library with `dlopen()` and fall back to the built-in
Stack Dark colours.

## Build

The dialog's title bar is [stack-ui](https://github.com/davekok/stack-ui)'s
(`stack-ui-dev`, from apt.davekok.nl). stack-ui loads this library with
`dlopen()`, so stack-theme stays optional for the apps.

    su -c 'apt install build-essential pkg-config stack-ui-dev libgtk-4-dev re2c lemon'
    make
    make check          # tests: core, library, client header
    make fuzz           # the core under ASan/UBSan, with random inputs
    su -c 'make install'   # PREFIX=/usr/local

## License

GPL-3.0-or-later, like the other Stack programs.
