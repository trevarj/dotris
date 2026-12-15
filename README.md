# `⣼⢠⡄⢤⠄⡤⢠⢀⡤`

Mini Tetris made with dots

## How To Play

- **Marathon**: Chase a high score until you top out.
- **Sprint**: Clear 40 lines as fast as you can.
- **Daily Dig**: Clear all eight original garbage rows as fast as you can.
  The starting board and piece sequence (shuffled bags) are the same for
  everyone on a given UTC date. Restarting retries the same challenge, even
  after UTC midnight; return to the menu to get the new day's challenge.
  Only the latest recorded date's best Daily Dig time is kept locally.

Local records are stored in `$XDG_STATE_HOME/dotris/records`, defaulting to
`$HOME/.local/state/dotris/records`.

### Controls

| Key | Action |
| --- | --- |
| Left / Up / `a` / `w` (menu) | Previous mode, wrapping at the first mode |
| Right / Down / `d` / `s` (menu) | Next mode, wrapping at the last mode |
| Enter | Start, resume, or return from help |
| Left / `a`, Right / `d` | Move left or right |
| Down / `s` | Soft drop |
| Up / `w` / `x` | Rotate clockwise |
| `z` | Rotate counterclockwise |
| Space | Hard drop |
| `c` | Hold or swap the held piece |
| `p` | Pause or resume |
| Esc | Back or pause |
| `?` | Help |
| `r` / `m` (pause or results) | Restart or return to the menu |
| `g` / `e` | Toggle the ghost piece or visual effects |
| `q` | Quit |

### Display and startup options

The board is always 5 by 5 terminal cells, with one dot per block. In a direct
Kitty session, Dotris enables per-dot color graphics and animated artwork,
including the menu marquee and intermissions, once the terminal confirms
support. A four-line clear sends a spark shower over the screen.
Other terminals and terminal multiplexers use the text interface
with grayscale Braille for the board and previews. No terminal configuration
changes are needed. The game needs at least 9 columns and 8 rows. Zoom in or
increase your terminal font size to make the board larger.

- `--mono`: disable graphics and color.
- `--no-effects`: disable animations and the line-clear delay while keeping
  Kitty artwork static.
- `--sound`: enable the terminal bell for line clears and run results.
  Clearing several lines at once or making the winning clear rings once.
  Sound is off by default, follows your terminal's bell settings, and
  works independently of visual effects.
- `-v` / `--version`: print the version.
- `-h` / `--help`: print command-line help.

## Mechanics

Pieces come from shuffled bags containing one of each of the seven shapes.
The next three pieces are shown in the preview, and the ghost shows where the
current piece would land. Hold stores or swaps a piece; you cannot hold again
until the current piece locks.

### Scoring

The scoring is based on the BPS version of Tetris:

Lines      | Points
---        | ---
1          | 40
2          | 100
3          | 300
4 (tetris) | 1200

Add 50 points for each previous clearing piece in the current combo, and
600 for a back-to-back tetris. A **perfect clear** leaves the entire board
empty and adds 2,000 points on top of any combo and back-to-back bonuses.
Multiply the total by the level before the clear. A piece that clears no
lines ends the combo but does not break the back-to-back streak; clearing
one to three lines breaks it. Soft drops score 1 point per row and hard
drops score 2, even if they clear no lines.

### Levels

You level up every 10 lines cleared. Pieces fall faster, but the remaining
stack stays on the board.

## Troubleshooting

If the pieces are not rendering correctly (weird spacing between dots), you will probably
need to install another font that has custom
[Braille pattern](https://en.wikipedia.org/wiki/Braille_Patterns) characters.

Some fonts that have decent characters for Tetris pieces: 
[Terminus](https://files.ax86.net/terminus-ttf/), 
[Cozette](https://github.com/slavfox/Cozette), 
[Spleen](https://www.cambus.net/spleen-monospaced-bitmap-fonts/)

When using the Braille fallback in Kitty, these characters will be
[rendered programmatically](https://github.com/kovidgoyal/kitty/discussions/6152), not
using the configured font.

## Installing

Dotris is available through the [AUR](https://aur.archlinux.org/packages/dotris-git)
or can be built from source.

## Building

```
git clone https://github.com/trevarj/dotris && cd dotris
```

With Nix, use the pinned development environment to build and test:

```sh
nix develop path:. -c make
nix develop path:. -c make test
```

Without Nix, install a C99 compiler, GNU Make, `pkg-config`, and the development
files for wide-character ncurses (`ncursesw`) and zlib. Install Check to run the
tests.

```sh
make
make test
./dotris
```

Use `make install` to install the binary and man page.
