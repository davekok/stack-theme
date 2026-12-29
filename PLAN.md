# stack-theme: plan

One colour theme for the whole Stack desktop: StackTask, StackTerm,
StackFolder, StackGreeter, the labwc frames, the wallpaper (swaybg) and, as far
as possible, other GTK apps.

A theme is a text file with a few **primary** colours and **derived** colours.
Each derived colour is calculated from other colours. Both kinds can be changed
in the file. A shared library, `libstacktheme`, parses the file, does the
calculations and gives each program a fixed array of colours, indexed by an
enum. It watches the file and calls the program back when the theme changes.
The same library holds the theme dialog and manages the permissions that let
the login screen read the user's theme. The library is optional: a program
that can't find it keeps the colours it has today.

Everything a user would want to back up lives in **`~/.stack`**: their themes
and wallpapers, and (moved there from `~/.config`) the other Stack programs'
settings. See §3.

## 1. Where things are today (audit, 2026-12-29)

Every colour is hard-coded:

| Where | Colours | How |
|---|---|---|
| `stackfolder/main.c` ~7140-7310 | ~108 | CSS string, `FRAME_COLOR`, `FOLDER_RED` |
| `stacktask/main.c` ~3990-4065 | ~82 | CSS string, `FRAME_COLOR` |
| `stackterm/main.c` 24, 84-94, ~1510-1555, cairo 416-485 | ~42 | CSS, VTE palette (Tango 16), cairo `rgb()` |
| `stackgreeter/main.c` 31, ~860-916 | ~40 | CSS string, `FRAME_COLOR`; wallpaper in `stackgreeter.conf` |
| `stack-desktop/themes/Stack/openbox-3/themerc` | 22 | labwc theme |
| `stack-desktop/labwc/autostart` | – | `swaybg -i /usr/share/images/desktop-base/default -m fill` |

Every app also sets `gtk-application-prefer-dark-theme`.

Many values are near-duplicates that came about by accident. For example,
`#3a7bc2` and `#3a7cc2` are both "accent hover", and `#d8d8d6`, `#dcdcda` and
`#cfcfcd` are all "body text". **Decision (2026-12-29):** each group of
near-duplicates becomes one *derived* key, calculated from a primary colour.
Nothing is kept as a hard-coded hex value apart from the primaries.
Stack Dark therefore reproduces today's look closely, but not bit for bit:
values may shift by a few units out of 255.

The theme menu entry goes in **StackTask's session card**, the one the ⋮
button opens (`stacktask/main.c` ~2785-2830). Today it holds the recent
notifications, a "Do not disturb" row, a separator, and the info, lock, log
out, restart and shut down icons. See §8.

## 2. Repository and packages

New repo `~/src/stack/stack-theme`, following the other Stack repos: plain
Makefile, own version starting at 0.1.0, signed tags, GitHub release and apt.
The repo needs its local signing key and `core.sshCommand` set up.

```
stack-theme/
  stack-theme.abnf      the file syntax (RFC 5234)
  lib/core/             GLib-free core, unit-tested on its own:
    lexer.re              re2c lexer
    grammar.y             lemon grammar -> statement tree
    ast.c ast.h           nodes (arena allocated)
    eval.c                references, functions, cycles -> colour array
    color.c               sRGB/HSL/OKLCH conversion, mix, contrast
    keys.def              THE colour key list (X-macro): enum, names, docs
    fonts.def             font and font-size keys with their defaults (X-macro)
  lib/watch.c           GFileMonitor/inotify on the default link and its target
  lib/gtk.c             CSS provider, prefer-dark, main loop hookup
  lib/dialog.c          the theme dialog (§8)
  lib/access.c          the login screen's access to ~/.stack (ACLs, §7)
  lib/export.c          labwc themerc and gtk.css writers
  include/stack-theme.h public API
  client/stack-theme-client.h  header-only dlopen shim, copied into each app
  client/stack-theme-defaults.h generated from themes/stack-dark.stack-theme
  themes/*.stack-theme  predefined themes
  examples/             sample themes + invalid/ syntax-error samples (test input)
  tool/main.c           `stack-theme` program: session + CLI
  tests/                lexer/parser/eval tests, golden output
  debian/
```

**One library, with GTK.** Every program that uses it is a GTK4 program, the
greeter included. So the library links GTK4 (and libacl) and does the GTK
work itself: watching the file in the GLib main loop, keeping a CSS provider
up to date, showing the dialog. That leaves each app with very little code.
The parser and evaluator stay a GLib-free core inside it, so they can be
tested and fuzzed without a display.

Debian packages:
- `libstacktheme0`: `/usr/lib/<triplet>/libstacktheme.so.0`. Depends on
  GTK4 and libacl1.
- `libstacktheme-dev`: header, `.so` link, pkg-config file. The apps don't
  need it to build, because they use the copied shim.
- `stack-theme`: the `stack-theme` program (session and CLI) and
  `/usr/share/stack-theme/*.stack-theme`. Depends on `libstacktheme0`.
- The apps get `Recommends: stack-theme`, not `Depends`. Without it they look
  the way they do today.

## 3. Files and paths

### `~/.stack` (decided 2026-12-29)

| Path | Meaning | Login screen may read |
|---|---|---|
| `~/.stack/` | Stack's folder in the home, mode `0700` | pass through only |
| `~/.stack/themes/*.stack-theme` | user themes | yes |
| `~/.stack/themes/default.stack-theme` | symlink to the selected theme, here or in `/usr/share/stack-theme` | yes |
| `~/.stack/backgrounds/` | wallpapers; the dialog copies a chosen image here | yes |
| `~/.stack/labwc/` | labwc config (was `~/.config/stack/labwc`) | no |
| `~/.stack/stacktask/pinned` | pinned apps (was `~/.config/stacktask/pinned`) | no |
| `~/.stack/stackfolder/settings.ini` | view settings (was `~/.config/stackfolder/settings.ini`) | no |
| `/usr/share/stack-theme/*.stack-theme` | predefined themes (read-only) | yes |

`~/.stack` holds what a user makes and would miss: themes, wallpapers,
settings. It's a single folder to back up or copy to another machine.
Generated files stay where their programs look for them, and are rewritten
from the theme whenever it changes:
- the labwc window theme in `~/.local/share/themes/Stack/`
- the GTK colour overrides in `~/.config/gtk-4.0/gtk.css` and
  `~/.config/gtk-3.0/gtk.css`

The theme is resolved in this order:
1. `~/.stack/themes/default.stack-theme` if the link resolves and the file
   parses.
2. Otherwise the compiled-in Stack Dark theme. This is the same as today.

A syntax error never leaves a program without colours. It keeps the last good
theme and reports the error (`stack_theme_error()`, and the dialog shows it).

The link is changed atomically: make `default.stack-theme.tmp`, then
`rename()` it over the old link. The watcher never sees a missing link.

### Moving the existing settings

Three Stack programs keep settings in `~/.config` today; StackTerm keeps
none. StackGreeter's own state stays where it is: that's the login screen's
memory (`/var/lib/greetd/.local/state/stackgreeter/state`), not a user's
setting.

| Program | Today | Moves to |
|---|---|---|
| StackTask | `~/.config/stacktask/pinned` (`stacktask/main.c:4226`) | `~/.stack/stacktask/pinned` |
| StackFolder | `~/.config/stackfolder/settings.ini` (`stackfolder/main.c:220`) | `~/.stack/stackfolder/settings.ini` |
| stack-session | `~/.config/stack/labwc/` (`stack-desktop/stack-session.sh`) | `~/.stack/labwc/` |

Each program moves its own file **once**, on start. If the new path doesn't
exist and the old one does, it `rename()`s the old one to the new path; both
are in the home, so this is a single atomic step. If both exist, the new one
wins and the old one is left alone. The code is a few lines per program,
`stack_dir()` plus the move, and doesn't use the library: these programs must
keep working without stack-theme installed. Each program's README and
release notes mention the move. The old paths are no longer read after the
release that moves them.

The programs create `~/.stack` with mode `0700` when it doesn't exist.

## 4. The file format

An example first; the exact syntax follows below. `//` and `/* */` are
comments. `#` can't be used for comments because it starts hex colours.
Statements end in `;`.

```
// Ocean: Stack Dark with a teal accent and its own wallpaper
name "Ocean";
extends "stack-dark";            // start from another theme's formulas

background {
    image "~/.stack/backgrounds/ocean.jpg";
    mode  fill;                  // fill | fit | center | tile | stretch | solid
    color #10202a;               // behind the image, or the whole bg for solid
}

primary {
    accent  = #2a9d8f;           // the other primaries come from stack-dark
    frame   = #2f3a3d;
}

derived {
    step          = 6%;          // a helper: a number, not a key
    accent-hover  = lighten(accent, step);
    selection     = mix(accent, base, 30%);
    focus-ring    = lighten(accent, 30%);
    // keys not set here keep stack-dark's formulas, with Ocean's primaries
}
```

- `primary` and `derived` both hold `name = expr;`. The only difference is
  how the dialog treats them: primaries get colour buttons and derived
  colours get formula fields.
- A name that matches a key from `keys.def` fills that slot of the output
  array. Any other name is a helper variable that other expressions can use
  (for example `mid = mix(frame, base, 50%);`).
- **Inheritance gives sensible defaults.** A key the file doesn't set is
  taken from the `extends` theme, and in the end from the compiled-in Stack
  Dark. Inherited keys keep their *formula* and are evaluated with *this*
  file's values. So a theme with only a `primary` block, say a new accent and
  frame, still gets matching hover, selection and focus colours.

### Syntax (`stack-theme.abnf`, settled 2026-12-29)

The grammar is in its own file, [`stack-theme.abnf`](stack-theme.abnf) (RFC
5234, without RFC 7405 extensions, so the PhpStorm ABNF plugin loads it). The
lexer (re2c) and parser (lemon) are written from it.

It is **permissive**: like CSS's core syntax, it describes the *shape* of a
file, not its vocabulary. There are no keywords and no version line.
- A file is a list of **statements**. A statement is an identifier followed
  by any number of **components**, ending in `;` or in a `{ … }` **block** of
  more statements.
- Components are functions `f(…)`, groups `(…)` and `[…]`, hashes (`#2a9d8f`),
  numbers, percentages, dimensions (`9pt`, `30deg`), strings, identifiers and
  single-character delimiters such as `=` and `,`.
- `name "Ocean";`, `accent = #2a9d8f;`, `mode fill;`, `primary { … }` and a
  future `font mono { size 10pt; }` all have the same shape.

Only a file that breaks this grammar is rejected: an unclosed `{`, `(` or
string, a statement without `;`, a control character. The program then keeps
its last good theme.

The lemon grammar is short. The lexer gives `IDENT`, `FUNCTION` (an identifier
directly followed by `(`), `HASH`, `NUMBER`, `PERCENT`, `DIMENSION`, `STRING`,
`DELIM`, the brackets and `;`. The parser turns the file into a tree of
statement nodes, each with its component list.

### Meaning: what the library understands

After parsing, the library walks the tree and picks out what it knows. **Any
statement, block, function or value it doesn't understand is skipped with a
warning**, and whatever it would have set is inherited instead. Warnings carry
file, line and column, for example
`ocean.stack-theme:12:18: unknown function 'oklch', 'accent' inherited`. They
are available through `stack_theme_warnings()`; `stack-theme check` prints
them and the dialog shows them. They never stop a theme from loading.

Version 1 understands:

| Where | Statement | Meaning |
|---|---|---|
| top level | `name STRING;` | display name; without it, the file name |
| top level | `extends STRING;` | theme id to inherit from (see below) |
| top level | `background { … }` | the wallpaper |
| top level | `primary { … }`, `derived { … }` | assignments |
| `background` | `image STRING;` | absolute path, `~/…` (the theme owner's home), or relative to the theme file |
| `background` | `mode IDENT;` | `fill` `fit` `center` `tile` `stretch` `solid` |
| `background` | `color EXPR;` | colour behind the image; default `base` |
| `primary`, `derived` | `IDENT = EXPR;` | set a key or a helper variable |

An **EXPR** is exactly one component of these kinds:
- a hash of 3, 4, 6 or 8 hex digits, which is a colour
- a number or percentage (`40%` is `0.4`)
- an identifier naming a key or helper
- a known function whose comma-separated arguments are each an EXPR

Anything else is skipped, with a warning, and the name keeps its inherited
value. That covers two components (`a + b`), a dimension, a string, an unknown
function, wrong argument types or counts, and out-of-range values. Infix
operators, units or new functions can be added later without any old file
changing meaning.

Further rules:
- **The last one wins.** If a statement or a name appears twice, the later
  one counts, with a warning. `primary` and `derived` may each appear more
  than once; their assignments add up.
- **`primary` vs `derived`** matters only to the dialog: primaries get colour
  buttons, derived ones get formula fields. A primary that refers to another
  name is allowed, and the dialog shows it as a formula.
- **`extends`** takes a theme id: a file name without `.stack-theme`, with no
  `/`. It is looked up in `~/.stack/themes`, then
  `/usr/share/stack-theme`. It can go at most 8 levels deep. A loop, a missing
  theme or `default` gives a warning, and the theme inherits straight from
  the built-in Stack Dark.
- **A missing image** gives a warning, and the background shows as `solid`.
  The login screen also treats an image outside `~/.stack/backgrounds` and
  `/usr/share` as missing (§7).
- **Cycles** (`a = mix(b, …); b = mix(a, …);`) are skipped with a warning
  that shows the path. The names in the cycle are inherited.
- **Unused helpers** get a warning in `stack-theme check` only, which catches
  typos like `accnt = #2a9d8f;`.
- **Limits** (syntax errors): the file is at most 1 MiB, and blocks and
  calls nest at most 32 deep.

### Types and functions

There are two types, **colour** and **number**. Every key from `keys.def` must
evaluate to a colour; a key that evaluates to a number is skipped with a
warning. Helper variables may be numbers (`step = 6%;`).

Colours are sRGB with alpha. The calculation is done in floating point, and
the result is clipped to sRGB per channel.

| Function | Arguments | Result |
|---|---|---|
| `rgb(r, g, b)` | numbers 0-255 | opaque colour |
| `rgba(r, g, b, a)` | 0-255 and `a` 0-1 | colour |
| `hsl(h, s, l)` | `h` in degrees, `s` and `l` 0-1 | opaque colour |
| `mix(a, b, p)` | colours, `p` 0-1 | `a` with `p` of `b` blended in, sRGB, alpha too |
| `lighten(c, p)` / `darken(c, p)` | colour, `p` 0-1 | OKLCH lightness + / − `p`, clamped to 0-1 |
| `saturate(c, p)` / `desaturate(c, p)` | colour, `p` 0-1 | OKLCH chroma × (1 + `p`) / × (1 − `p`) |
| `rotate(c, deg)` | colour, any number | OKLCH hue + `deg` |
| `alpha(c, p)` | colour, `p` 0-1 | `c` with its alpha *set* to `p` |
| `contrast(bg, a, b)` | colours | whichever of `a` and `b` has the higher WCAG contrast on `bg`; `a` on a tie |

Fonts (§5) come later as a `font { … }` block. Version 1 already parses such
a block, and skips it.

### From nodes to the array

1. Parse each file into an AST in an arena: one arena per load, freed
   together.
2. Build a scope: this file's assignments, then the `extends` chain (at most 8
   deep, no loops), then the built-in theme.
3. Evaluate each key in `keys.def` by depth-first resolution with
   memoisation. Each name is unvisited, visiting or done; reaching a
   "visiting" name is a cycle, reported with its path. Anything not
   understood (wrong argument types, unknown functions or names, cycles) is
   a warning, and the name falls back to its inherited formula.
4. The result is `StackThemeColor colors[STACK_THEME_N_KEYS]` plus the
   background fields. Nothing else leaves the library.

## 5. Keys (`keys.def`)

The keys are fixed and listed once as an X-macro:
`KEY(FRAME, "frame", "#353535", "window frames and title bars")`. From it
come the enum, the name table, the CSS variable names (`--st-frame`) and the
compiled-in fallback.

**Rule:** only the primaries hold literal colours. Every other key is
derived: a formula over primaries (directly, or through other derived keys).
That includes the near-duplicates, which collapse into one derived key per
role. The hex values below are today's colours: phase 0 fits a formula to each
one, not a literal.

Primaries (draft): `frame` (`#353535`), `base` (`#000000`), `text`
(`#eeeeec`), `accent` (`#2f6db0`), `danger` (`#c01c28`), `warning`
(`#e5a50a`), and the terminal palette `term-0` … `term-15`. The built-in
theme sets the terminal palette to Tango, so a theme that doesn't mention
it inherits Tango. Everything else is derived. For example, `text-dim`,
`text-muted` and `text-faint` are `mix(text, frame, …)` at different
strengths, `side-1`/`side-2`/`list-hover` are `mix(base, frame, …)`, and
`info`/`active`/`focus-ring`/`selection` come from `accent`.

Derived keys, first draft, to be finished in phase 0:

- **Surfaces:** `frame`, `frame-hover`, `surface` (greeter bg `#1e1e1e`),
  `base` (`#000000`), `side-1` (`#141414`), `side-2` (`#0e0e0e`),
  `row-hover` (`#222222`), `list-hover` (`#161616`), `field`, `field-hover`,
  `button`, `button-hover`, `button-checked`, `popover`, `preview`
  (`#0a0a0a`), `separator`, `menu-border` (`#1b1b1b`), `shadow`,
  `highlight` (`rgba(255,255,255,.06)`)
- **Text:** `text` (`#eeeeec`), `text-strong` (`#ffffff`), `text-body`
  (`#d8d8d6`), `text-dim` (`#a8a8a6`), `text-backdrop` (`#919190`),
  `text-muted` (`#8a8a88`), `text-faint` (`#6e6e6c`), `text-disabled`
  (`#5c5c5a`)
- **Accent:** `accent` (`#2f6db0`), `accent-hover`, `accent-text`,
  `selection` (`#3d5a80`), `focus-ring` (`#8ab4e8`), `focus-bg`
  (`#1e2a3a`), `drop` (`#2d5a8c`), `info` (`#3584e4`), `active` (`#78aeed`)
- **Status:** `danger` (`#c01c28`), `danger-hover`, `danger-text`, `danger-fill-text`
  (`#f66151`), `error-text` (`#f08a8a`), `error-bg` (`#5a1e22`), `warning`
  (`#e5a50a`), `folder-mark` (`#ff4f4f`)
- **Terminal (derived):** `term-fg` (`#d8d8d8`, from `text`), `term-bg`
  (`base`), `term-cursor`, `term-prompt` (`#d97757`)
- **Terminal palette (primary, decided 2026-12-29):** `term-0` … `term-15`,
  defaulting to Tango (`#2e3436 #cc0000 #4e9a06 #c4a000 #3465a4 #75507b
  #06989a #d3d7cf #555753 #ef2929 #8ae234 #fce94f #729fcf #ad7fa8 #34e2e2
  #eeeeec`)

ABI rule: new keys are **only appended**. The library exports
`stack_theme_n_keys()`. A program built against fewer keys reads only the
ones it knows. A program that knows more keys than the installed library
uses its compiled-in defaults for the extra ones.

### Fonts and font sizes (`fonts.def`, decided 2026-12-29)

Fonts and sizes are in the **library** from version 1, but **not in the theme
file** yet. Each key has a default value, and for now a lookup always returns
that default. A later version adds a `font {}` block to the grammar. The API
and the apps don't change then; the values just start coming from the file.

The keys are an X-macro, like the colours:
`FONT(SIZE_BODY, "size-body", SIZE, "9.5", "list rows, search, menus")`.
Draft, from the audit of today's CSS:

| Key | Default | Used for today |
|---|---|---|
| `font-ui` | `Sans` | all UI text (16× `font-family: Sans`) |
| `font-mono` | `monospace` | StackFolder permission bits |
| `font-term` | `""` (VTE's default, the system monospace) | StackTerm |
| `size-tiny` | 6pt | StackTerm activity dot |
| `size-mini` | 6.5pt | |
| `size-xsmall` | 8pt | calendar day names, permission bits |
| `size-small` | 8.5pt | preview text |
| `size-label` | 9pt | titles, hints, labels (19×) |
| `size-body` | 9.5pt | rows, search, lists (10×) |
| `size-normal` | 10pt | greeter |
| `size-title` | 10.5pt | StackFolder name |
| `size-large` | 11pt | |
| `size-xlarge` | 12pt | StackFolder empty-page title |

Phase 0 maps every use to a key (as with colours, one key per role, not per
value). Weights (bold) stay in the apps' CSS. Radii and padding are out of
scope.

## 6. Library API

```c
typedef struct { float r, g, b, a; } StackThemeColor;
typedef enum {
#define KEY(id, name, def, doc) STACK_THEME_##id,
#include <stack-theme/keys.def>
    STACK_THEME_N_KEYS
} StackThemeKey;
typedef enum { STACK_THEME_BG_FILL, ..., STACK_THEME_BG_SOLID } StackThemeBgMode;
typedef struct StackTheme StackTheme;
typedef void (*StackThemeChanged)(StackTheme *t, void *user);

/* the user's default theme, watched in the GLib main loop; callback is
 * required and runs after the theme's CSS provider has been reloaded */
StackTheme *stack_theme_open(StackThemeChanged cb, void *user);
/* any file, not watched: dialog previews, `stack-theme check` */
StackTheme *stack_theme_load(const char *path);
/* a user's default theme as the login screen may see it: not watched, `~`
 * is that user's home, images only from their ~/.stack/backgrounds or
 * /usr/share; NULL when there is none or it can't be read */
StackTheme *stack_theme_load_for_user(const char *user);
void        stack_theme_close(StackTheme *t);

/* GTK: a provider holding ":root { --st-…: … }", reloaded on every change;
 * add it to the display once */
GtkStyleProvider *stack_theme_css_provider(StackTheme *t);
gboolean          stack_theme_prefer_dark(StackTheme *t);  /* from frame's luminance */

/* the theme dialog (§8): one per process, presented again if already open */
void stack_theme_dialog_present(GtkWindow *parent);

/* the login screen's access to ~/.stack/themes and ~/.stack/backgrounds (§7) */
typedef enum {
    STACK_THEME_ACCESS_OFF,
    STACK_THEME_ACCESS_ON,
    STACK_THEME_ACCESS_PARTIAL,      /* some ACL entries missing: repair turns it on */
    STACK_THEME_ACCESS_UNSUPPORTED,  /* the home's filesystem has no ACLs */
    STACK_THEME_ACCESS_NO_GREETER,   /* no greeter user on this system */
} StackThemeAccess;
StackThemeAccess stack_theme_greeter_access(void);
gboolean         stack_theme_set_greeter_access(gboolean on, GError **error);

unsigned               stack_theme_n_keys(void);
const StackThemeColor *stack_theme_colors(StackTheme *t);
const char            *stack_theme_key_name(StackThemeKey k);
const char            *stack_theme_name(StackTheme *t);
const char            *stack_theme_bg_image(StackTheme *t);  /* NULL: none */
StackThemeBgMode       stack_theme_bg_mode(StackTheme *t);
const char            *stack_theme_path(StackTheme *t);      /* resolved file */
const char            *stack_theme_error(StackTheme *t);     /* last syntax error or NULL */
const char *const     *stack_theme_warnings(StackTheme *t);  /* NULL-terminated, may be empty */
char                  *stack_theme_css(StackTheme *t);       /* ":root{--st-frame:#353535;…;--st-font-ui:Sans;--st-size-body:9.5pt}" */

/* fonts and sizes: key/value lookup, always the key's default for now.
 * t may be NULL, which also gives the default. */
typedef enum {
#define FONT(id, name, type, def, doc) STACK_THEME_##id,
#include <stack-theme/fonts.def>
    STACK_THEME_N_FONTS
} StackThemeFont;
unsigned    stack_theme_n_fonts(void);
const char *stack_theme_font_name(StackThemeFont k);              /* "size-body" */
const char *stack_theme_font_family(StackTheme *t, StackThemeFont k); /* NULL for a size key */
double      stack_theme_font_size(StackTheme *t, StackThemeFont k);   /* points; 0 for a family key */
```

Fonts follow the same ABI rule as colours: keys are only appended, and
`stack_theme_n_fonts()` tells which ones the installed library knows.

**Watching.** The library watches `~/.stack/themes/` (link created, moved or
deleted, file written), the link target's directory (editors that save by
rename) and each `extends` file's directory, with `GFileMonitor` in the
program's main loop. Events within 150 ms are gathered and handled once.
Then the library reloads. Only if the reload succeeds *and* the colours or
background really changed does it reload the CSS provider and call the
callback. If `~/.stack/themes` doesn't exist yet, it watches its parent until
it appears.

Every program does this work itself. That's fine: the work is a few
milliseconds of parsing, once per change.

## 7. In each program

**The shim (`stack-theme-client.h`, header-only, copied into each app):**
- It calls `dlopen("libstacktheme.so.0", RTLD_NOW)` and `dlsym`s the API. If
  either fails, it stays silent and the app uses `stack-theme-defaults.h`,
  which holds the current colours as a `:root { … }` string and an array.
- `stack_theme_client_init(void (*changed)(void*), void*)` adds the theme's CSS
  provider (or the defaults) to the display at
  `GTK_STYLE_PROVIDER_PRIORITY_APPLICATION - 1`. From then on the library
  keeps it current, and GTK restyles every widget by itself.
- `stack_theme_client_color(STACK_THEME_X)` returns a colour for code that
  doesn't go through CSS.
- `stack_theme_client_has_dialog()` and `stack_theme_client_dialog(parent)`
  for StackTask's Theme… row.

**The app changes (mechanical):** every `#rrggbb` in the CSS strings becomes
`var(--st-name)`. GTK 4.16 and later support CSS custom properties; Debian 13
ships 4.18. Phase 0 checks that `:root` works in GTK; if not, `window` or `*`
does the same job. `FRAME_COLOR` and the other macros go away. The extra
work per app:
- **Fonts in CSS:** `font-family: Sans` and `font-size: 9pt` become
  `var(--st-font-ui)` and `var(--st-size-label)` and so on, so a later font
  block in the file needs no app changes. The shim's
  `stack_theme_client_font_family()` and `stack_theme_client_font_size()` serve
  code outside CSS (the Pango "Sans Bold" in StackTerm at line 464).
- **StackTerm:** `vte_terminal_set_colors()` with `term-*` again in the
  `changed` callback. `font-term` goes to `vte_terminal_set_font()` when it
  isn't empty. The cairo colours (416-485, 1340) come from
  `stack_theme_client_color()`, and the drawing areas get
  `gtk_widget_queue_draw()`.
- **StackFolder:** `FOLDER_RED` becomes `folder-mark`, and it redraws its
  drawing areas.
- **StackTask:** nothing beyond the CSS. It also gets the Theme… row in its
  session card (§8).
- **prefer-dark:** each app sets it from the luminance of `frame`, so built-in
  GTK widgets (dialogs, scrollbars) match a light theme.

**swaybg and labwc:** `stack-theme session` handles both. It's a small
long-running process started from `stack-desktop/labwc/autostart` in place of
the `swaybg` line. It opens the theme with the library and on every change:
1. Restarts its `swaybg` child with the new `image`, `mode` and `color`. It
   starts the new one before killing the old one, so there's no flash. If
   `stack-theme` isn't installed, the autostart falls back to the current
   `swaybg` line.
2. Writes `~/.local/share/themes/Stack/openbox-3/themerc`, with symlinks to
   the system theme's PNGs. That theme comes before
   `/usr/share/themes/Stack` in labwc's search path. Then it runs
   `labwc --reconfigure`.
3. Writes the GTK files (§9).
4. If the login screen has access, re-applies its ACLs to anything new in
   `~/.stack/themes` and `~/.stack/backgrounds`. This covers files copied in
   with `cp -p` or by other tools, which may have dropped the inherited
   entry.

**StackGreeter (decided 2026-12-29: ACLs).** greetd runs the greeter as the
system user `_greetd`, not as root. On Debian 13 home folders are `0700`, so
by default it can't read anything in a user's home. A user who wants the
login screen to show their theme gives `_greetd` exactly that access with
ACLs. No new group, no world execute bit on the home, and other users get
nothing:

```
setfacl -m u:_greetd:x   ~                    # pass through the home, no listing
setfacl -m u:_greetd:x   ~/.stack             # pass through ~/.stack, no listing
setfacl -m u:_greetd:rX  ~/.stack/themes ~/.stack/backgrounds   (and their files)
setfacl -d -m u:_greetd:rX ~/.stack/themes ~/.stack/backgrounds # new files inherit it
```

- **The library does this**, not the user: `stack_theme_set_greeter_access()`,
  behind a switch in the dialog, "Show my theme on the login screen".
  Switching it off removes every `u:_greetd` entry again, the default ACLs
  included. Any user can set ACLs on their own files, so no root and no
  group membership is needed.
- **Only themes and wallpapers are readable.** Pinned apps, StackFolder's
  settings and the labwc config sit in `~/.stack` too, but `_greetd` can only
  pass through `~/.stack`, not list it or read anything else in it.
- **New files are covered.** The default ACL applies to new files whatever
  the user's umask is, including files that editors save by renaming. The
  session re-applies the entries for files that arrive without them (§7,
  swaybg and labwc, item 4).
- **The greeter user's name** comes from the build (`GREETER_USER`, default
  `_greetd`) and is checked with `getpwnam()`.
- **No ACL support** (an NFS home, for example): the switch is greyed out with
  "Your home folder doesn't support this". The library doesn't fall back to a
  world execute bit by itself.

The greeter then does:
- For the **remembered** user only, as asked: `stack_theme_load_for_user()`
  reads `<home>/.stack/themes/default.stack-theme`, which may point into
  `/usr/share/stack-theme`. It doesn't watch the file.
- **It treats the file as untrusted.** It's written by the user and read by
  a system account. The parser has the size and depth limits of §4 and is
  fuzzed in phase 1. A background image is used only if its real path lies in
  that user's `~/.stack/backgrounds` or in `/usr/share`, and is at most
  32 MiB.
- **Fallbacks:** no remembered user, no access, no file or no library means
  today's colours and the `stackgreeter.conf` wallpaper.
- Optional, later: switch to a user's theme when the typed user name changes.

## 8. Theme dialog

**Where:** StackTask's session card (⋮). A **Theme…** row goes directly
above "Do not disturb", built the same way: a flat `st-action` button with a
left-aligned label (`dnd_button()` is the model). Clicking it closes the card
and calls `stack_theme_dialog_present()`. If the library isn't installed, the
row is left out, so StackTask without it looks exactly as it does today. The
theme can be set only here, one place for the whole desktop.

**What:** the dialog is **in the library** (`lib/dialog.c`). StackTask
shows it in its own process, a normal window rather than a layer-shell
surface, with one call. A second click while it's open brings it to the
front. `stack-theme dialog` shows the same dialog from a terminal, for
testing or for a desktop without StackTask.

The dialog is compact, one panel in the Stack card style:
- A list of themes, predefined then the user's. Each row shows the name and a
  strip of swatches (frame, base, text, accent, danger). Clicking a row
  selects the theme: it re-points `default.stack-theme`, and every running
  program updates on its own. A check marks the current theme.
- **New** creates `~/.stack/themes/<name>.stack-theme`
  with `extends` pointing at it, and opens the editor.
  **Delete** appears for user themes only; if the deleted theme was the
  default, the default falls back to Stack Dark.
- **Editor:**
  - name
  - a `GtkColorDialogButton` per primary colour
  - background image (file chooser) and mode (dropdown). The chosen image
    is copied to `~/.stack/backgrounds/`, so it's part of the backup and
    the login screen can read it; the theme refers to the copy.
  - a "Derived" expander with a formula field per key, showing warnings inline
    as you type
  - Save writes the file atomically. If the theme being edited is the
    default, the whole desktop follows live, which is the preview.

  The editor writes only what differs from the theme it extends, so the
  files stay small and readable.
- **"Show my theme on the login screen"**: a switch at the bottom. It sets or
  removes the ACLs (§7) and shows their state, including "partly set, switch
  on to repair" and "not supported here".

Predefined themes for 0.1.0: **Stack Dark** (today's look, from six
primaries),
**Stack Light** and one or two accent variants (for example Stack Dark
Green). The variants mostly just set a different `accent`, which shows that
the derived colours do their job.

## 9. GTK theme (best effort)

The Stack apps are covered by their own CSS. For other GTK apps,
`stack-theme session` writes:
- `~/.config/gtk-4.0/gtk.css` and `~/.config/gtk-3.0/gtk.css`: a block between
  `/* stack-theme begin */` and `/* stack-theme end */` with `@define-color`
  for the Adwaita and libadwaita named colours (`window_bg_color`,
  `accent_bg_color`, `view_bg_color`, `headerbar_bg_color`, ...), mapped from
  the keys. Anything else in the file is kept.
- `gsettings set org.gnome.desktop.interface color-scheme prefer-dark|prefer-light`
  from the luminance of `frame`, and `accent-color` set to the nearest of
  GNOME's fixed accent names.

Running apps read `gtk.css` only at start. Changing `color-scheme` makes many
of them restyle, but not all. Phase 7 tests this; "new apps get it, running
ones mostly do" is an acceptable result. Qt apps and the cursor theme are out
of scope.

## 10. Phases

0. **Keys and checks.** Finish `keys.def` and `fonts.def` from the audit: the primaries and
   one derived key per role, with every near-duplicate mapped to a key.
   Write `stack-dark.stack-theme` with literals only in `primary`, and fit a
   formula to each derived key. A small script searches the `mix`/`lighten`
   amount that comes closest. Check that GTK accepts `var()` with `:root`.
   *Done when* the golden test `stack-theme dump stack-dark` lands every
   audited colour within ΔE(OKLab) 0.02 of the key it was folded into
   (invisible side by side). The few that don't fit get a closer formula,
   never a literal.
1. **libstacktheme core:** re2c lexer, lemon parser, AST, evaluator, colour
   maths, API, inotify watcher. A `stack-theme` CLI with `check FILE`,
   `dump [FILE]`, `css` and `list`. Tests: a valid and an invalid sample for
   each rule in `stack-theme.abnf`, every syntax error and warning with
   line and column, cycles, `extends`, a missing link, a link swapped during
   a read, editors that save by rename. Fuzz the core (AFL++ or libFuzzer)
   with `examples/` as the seed, because the greeter parses users' files.
2. **Packaging:** set up the repo (signing key, sshCommand), Makefile
   (`re2c` and `lemon` as build-depends), Debian packages, v0.1.0 tag,
   release and apt. Generate `stack-theme-defaults.h` and the shim.
3. **Port the apps,** one release each: StackTask, then StackTerm
   (VTE + cairo), then StackFolder. StackTask's and StackFolder's releases
   also move their settings to `~/.stack` (§3). Test each with the library
   missing (looks the same as today), with Stack Dark (screenshots side by
   side with the previous version show no visible difference), and with a
   switch to Stack Light while running.
4. **`stack-theme session`:** swaybg, the labwc themerc, the autostart change
   in stack-desktop (with fallback). The same stack-desktop release moves
   `~/.config/stack/labwc` to `~/.stack/labwc` in `stack-session.sh` and its
   README.
5. **Access and StackGreeter:** `lib/access.c` with tests on a scratch
   filesystem (ext4 with ACLs, tmpfs, and one without ACL support), then
   `stack_theme_load_for_user()` in the greeter, the image path check, the
   fallbacks, a release.
6. **Dialog** in the library, the access switch, and the Theme… row in
   StackTask's session card.
7. **GTK export.**
8. **Docs:** a README with the file format and key reference, and a
   `stack-theme(5)` man page.

## 11. Status

**0.1.0 (first version, 2026-12-29), not yet released:**
- **Phase 1:** `keys.def` (63 colour keys), `fonts.def` (13 font keys),
  re2c lexer, lemon parser, interpreter, evaluator with late binding,
  warnings and syntax errors as in §4, and OKLab colour maths.
- **Phase 2, partly:** a Makefile that builds `libstacktheme.so.0`, the
  `stack-theme` CLI (`check`, `dump`, `css`, `list`, `set`, `defaults-h`), the
  pkg-config file and the predefined themes. Debian packaging, the repo and
  the release are still to do.
- **The GTK layer:** `stack_theme_open()` with GFileMonitor watching and a
  150 ms debounce, the CSS provider, `stack_theme_load()`,
  `stack_theme_load_for_user()` with the image restriction, and the font
  lookups.
- **`client/stack-theme-client.h`:** the dlopen shim, plus the generated
  `stack-theme-defaults.h`.
- **Tests:** `make check` runs `test-core` (306 checks: every example, the
  expected warnings and errors, the audit), `test-lib` (reloads on real file
  changes) and `test-client` (with and without the library). `make fuzz`
  runs the core under ASan/UBSan; 230,000 mutated themes found nothing.

**Found while building:**
- This lemon (Debian 13) asserts on a state whose only action is an empty
  reduction. The grammar therefore has no empty lists: an empty
  component list or block gets its own rule. The language is the same.
- The CLI links the core only, without GTK, so it can generate
  `stack-theme-defaults.h` during the build.
- `extends "stack-dark"` always means the built-in theme, unless you have
  your own `~/.stack/themes/stack-dark.stack-theme`.
- Audit: 8 of the 49 audited colours are more than 0.02 from Stack Dark,
  with 0.052 the worst. Some of these are keys that fold two clearly
  different old colours (`text-muted`: `#8a8a88` and `#9a9a98`). Phase 0
  decides between better formulas and splitting those keys. `test-core`
  fails above 0.06.

**Done since (2026-12-29), not yet committed or released:**
- **Phase 3:** StackTask (with the Theme… row and the pinned move), StackTerm
  (VTE palette, cairo, live switch) and StackFolder (folder-mark icons
  redrawn live, the settings move) use the shim. Nothing is hard-coded in
  them any more, apart from StackTerm's red `>` in its tiles (`#ff4f4f`).
- **Phase 4:** `stack-theme session` (swaybg, labwc themerc, ACL refresh);
  stack-desktop's autostart runs it with swaybg as fallback, and
  `stack-session` moves `~/.config/stack/labwc` to `~/.stack/labwc`.
- **Phase 5:** StackGreeter shows the remembered user's theme and
  background through `stack_theme_client_use_user()`; otherwise as before.
  Its shut-down icon hover (`#ff7b63`) is still a literal.
- The library sets GTK's light/dark (plain Adwaita) for programs using its
  provider; the key `danger-fill-text` was added.

**Next:** phase 0's remaining fit; the access ACLs (needs `libacl1-dev`); the
dialog; `stack-theme session`; porting the apps; Debian packaging and the
first release.

## 12. Open questions

None at the moment.

Decided 2026-12-29:
- Near-duplicates are derived keys.
- The terminal palette is in the theme, Tango by default.
- Fonts and sizes are in the library with defaults, and come into the file
  format later.
- The grammar is permissive and has no version line.
- The login screen reads the user's theme through ACLs, managed by the
  library.
- One GTK library holds the dialog and the access management.
- User files move to `~/.stack`.
