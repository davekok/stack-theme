# Example themes

Sample `.stack-theme` files for the format described in `../PLAN.md` §4 and
`../stack-theme.abnf`. They double as test input: every file here must parse,
and every file in `invalid/` must fail with the message given in its header
comment.

| File | Shows |
|---|---|
| `stack-dark.stack-theme` | The built-in theme. Sets every key: six primaries, the Tango terminal palette, and a formula for every other colour. The amounts are a first fit to the old hard-coded colours. |
| `stack-light.stack-theme` | Light primaries on top of Stack Dark's formulas, overriding only the few formulas that assume a dark theme. |
| `stack-dark-green.stack-theme` | The smallest useful theme: one new accent, and everything derived from it follows. |
| `ocean.stack-theme` | Its own wallpaper (in `~/.stack/backgrounds`, with a fallback colour), a few primaries, and a number helper (`step`). |
| `ember.stack-theme` | A terminal palette made with `rotate` and `lighten` from one helper colour. |
| `from-the-future.stack-theme` | A theme for a later version. It parses fine; version 1 skips the parts it doesn't know and lists a warning for each, given in its header. |
| `invalid/*.stack-theme` | Syntax errors: an unclosed block, a missing `;`, an unclosed string, an unclosed call. The expected message is in each header. |

To use one before the dialog exists:

    mkdir -p ~/.stack/themes
    cp ocean.stack-theme ~/.stack/themes/
    ln -sfn ocean.stack-theme ~/.stack/themes/default.stack-theme
