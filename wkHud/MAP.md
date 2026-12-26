# wkHud site map

Generated from `src/sites.txt` by `gen_sites.py`. Addresses are WA.exe 3.8.1 as linked at 0x400000.
"seen" = confirmed by hiding it in a running match, "read" = taken from the code only.
"Fixed size" = the piece keeps its size when the view is zoomed, held at that window edge (tl, bc, ...) or at its world position.


## frame

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `render.queue` | CALL | 0x5340AF |  | seen running | WA draws the queued commands of the frame |

## timers, bottom left (turn controller entity)

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `timers` | CALL | 0x55E10F | bl | seen | every timer below in one call |
| `clock` | CALL | 0x55ECFC |  | seen | small clock above the turn timer (time elapsed) |
| `round_timer` | CALL | 0x55EB63 |  | read | round time left before sudden death, drawn above the clock |
| `clock.text` | TEXT | 0x55E986 |  | seen | "%02d:%02d" text of clock and round_timer (the parent tells which) |
| `clock.draw` | SCREEN_BITMAP | 0x55E9AA |  | seen | that text on screen |
| `speed.text` | TEXT | 0x55EC73 |  | read | game speed factor "%1.05fx", shown when the speed is not 1 |
| `speed.draw` | SCREEN_BITMAP | 0x55EC99 |  | read |  |
| `turn_extra.text` | TEXT | 0x55EDDE |  | read | a "%5d" counter left of the turn timer, behind a scheme flag |
| `turn_extra.draw` | SCREEN_BITMAP | 0x55EE04 |  | read |  |
| `turn_timer.frame` | SCREEN_BITMAP | 0x55EF68 |  | seen | the box behind the turn time |
| `turn_timer.text` | TEXT | 0x55F30B |  | seen | turn time left |
| `turn_timer.draw` | SCREEN_BITMAP | 0x55F331 |  | seen | the turn time digits |
| `turn_timer.split_a` | CALL | 0x55EFEC |  | read | turn time drawn as two separate digits (another display state) |
| `turn_timer.split_b` | CALL | 0x55F285 |  | read | as above, second state |
| `turn_timer.split.frame` | SCREEN_BITMAP | 0x55E9FF |  | read | inside split_a/split_b |
| `turn_timer.split.tens.text` | TEXT | 0x55EA26 |  | read |  |
| `turn_timer.split.tens` | SCREEN_BITMAP | 0x55EA5E |  | read |  |
| `turn_timer.split.units.text` | TEXT | 0x55EAA1 |  | read |  |
| `turn_timer.split.units` | SCREEN_BITMAP | 0x55EAD8 |  | read |  |
| `turn_timer.long.a.text` | TEXT | 0x55F0ED |  | read | three-part turn time (long turn times) |
| `turn_timer.long.a` | SCREEN_BITMAP | 0x55F12B |  | read |  |
| `turn_timer.long.b.text` | TEXT | 0x55F16E |  | read |  |
| `turn_timer.long.b` | SCREEN_BITMAP | 0x55F1A5 |  | read |  |
| `turn_timer.long.c.text` | TEXT | 0x55F1CC |  | read |  |
| `turn_timer.long.c` | SCREEN_BITMAP | 0x55F1F6 |  | read |  |

## wind, bottom right

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `wind.draw` | SCREEN_BITMAP | 0x506651 | br | seen | the whole wind bar |

## team list, bottom centre (team bars entity)

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `team.name.text` | TEXT | 0x5636E5 |  | seen | team name |
| `team.name` | SCREEN_BITMAP | 0x563719 | bc | seen | team name box |
| `team.bar.redraw` | CALL | 0x563771 |  | seen running | rebuilds a team's flag and health bar image when it changes |
| `team.bar` | SCREEN_BITMAP | 0x5638DA | bc | seen | flag and total health bar |
| `team.flag` | SCREEN_BITMAP | 0x563943 | bc | seen | team flag between name and bar |

## per worm (worm entity)

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `worm.sprite` | CALL | 0x511CFC |  | seen | the worm itself |
| `worm.sprite.draw` | SPRITE | 0x50FD89 |  | seen |  |
| `worm.labels` | CALL | 0x511D25 |  | seen | name and health above a worm |
| `worm.name.text` | TEXT | 0x5100A3 |  | seen |  |
| `worm.name` | ENTITY_BITMAP | 0x5100EF | entity | seen |  |
| `worm.health.text` | TEXT | 0x5101BE |  | seen |  |
| `worm.health` | ENTITY_BITMAP | 0x510242 | entity | seen |  |
| `worm.label3.text` | TEXT | 0x510128 |  | read | a third label line in the same function |
| `worm.label3` | ENTITY_BITMAP | 0x51016E | entity | read |  |
| `worm.fuel.text` | TEXT | 0x50FF47 |  | seen | jet pack fuel left, over the flying worm (state 0x78, worm+0x220) |
| `worm.fuel` | BITMAP | 0x50FF74 | world | seen |  |
| `worm.turn_arrow` | CALL | 0x511D31 |  | seen | bouncing arrow over the worm whose turn it is |
| `worm.turn_arrow.draw` | SPRITE | 0x50F8E7 |  | seen |  |
| `worm.crosshair` | CALL | 0x511D2A |  | seen | aiming crosshair |
| `worm.crosshair.draw` | SPRITE | 0x51D9D5 |  | seen |  |
| `worm.aim_extra` | CALL | 0x511D08 |  | read | a line and a sprite tied to aiming |
| `worm.aim_extra.line` | DRAW | 0x51996A |  | read |  |
| `worm.aim_extra.sprite` | SPRITE | 0x51999E |  | read |  |
| `worm.offscreen` | CALL | 0x511D20 |  | read | pointer and label for a worm outside the view |
| `worm.offscreen.arrow` | SPRITE | 0x50FA25 |  | read |  |
| `worm.offscreen.text` | TEXT | 0x50FA98 |  | read |  |
| `worm.offscreen.label` | BITMAP | 0x50FAF6 | world | read |  |
| `worm.arrows` | CALL | 0x511CF0 |  | read | two sprites drawn first (selection arrows) |
| `worm.arrows.a` | SPRITE | 0x513B02 |  | read |  |
| `worm.arrows.b` | SPRITE | 0x513B2B |  | read |  |
| `worm.bitmap_a` | CALL | 0x511CF5 |  | read | a world bitmap drawn before the worm sprite |
| `worm.bitmap_a.draw` | BITMAP | 0x50FCC3 |  | read |  |
| `worm.text_b` | CALL | 0x511D01 |  | read | a text label drawn after the worm sprite |
| `worm.text_b.text` | TEXT | 0x510324 |  | read |  |
| `worm.text_b.draw` | BITMAP | 0x51035B |  | read |  |
| `worm.overlay_c` | CALL | 0x511D48 |  | read | a sprite and a line |
| `worm.overlay_c.sprite` | SPRITE | 0x50076F |  | read |  |
| `worm.overlay_c.line` | DRAW | 0x500892 |  | read |  |
| `worm.cursor` | CALL | 0x511D4F |  | read | a sprite drawn last |
| `worm.cursor.draw` | SPRITE | 0x51041B |  | read |  |

## crates

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `crate.a` | CALL | 0x503DFA |  | seen running | crate drawing, first form |
| `crate.b` | CALL | 0x503DF4 |  | seen running | crate drawing, second form |
| `crate.a.sprite` | SPRITE | 0x50371B |  | read |  |
| `crate.a.text` | TEXT | 0x50374E |  | read | label over a crate |
| `crate.a.label` | BITMAP | 0x5037A5 | world | read |  |
| `crate.b.text` | TEXT | 0x503935 |  | read |  |
| `crate.b.label` | BITMAP | 0x50396A | world | read |  |
| `crate.b.sprite` | SPRITE | 0x5039CB |  | seen | the crate |
| `crate.b.text2` | TEXT | 0x503A8D |  | read |  |
| `crate.b.label2` | BITMAP | 0x503AC1 | world | read |  |

## fuse timers

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `mine` | CALL | 0x507910 |  | seen running | a mine and its countdown |
| `mine.sprite` | SPRITE | 0x506F75 |  | seen running |  |
| `mine.fuse.text` | TEXT | 0x5070CE |  | read | countdown over a triggered mine |
| `mine.fuse` | BITMAP | 0x5070FC | world | read |  |
| `missile.a` | CALL | 0x50BDB2 |  | seen running | projectile drawing, first form |
| `missile.b` | CALL | 0x50BDA3 |  | seen running | projectile drawing, second form |
| `missile.a.sprite` | SPRITE | 0x5090B4 |  | read |  |
| `missile.a.fuse.text` | TEXT | 0x509125 |  | read | fuse countdown over a projectile |
| `missile.a.fuse` | BITMAP | 0x509185 | world | read |  |
| `missile.b.fuse.text` | TEXT | 0x509339 |  | seen | fuse seconds over a thrown weapon |
| `missile.b.fuse.text2` | TEXT | 0x509372 |  | read |  |
| `missile.b.fuse` | BITMAP | 0x50939E | world | seen |  |

## whole-screen pieces drawn at the end of the frame

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `chat_panel` | CALL | 0x534302 |  | read | network chat panel (argument is its height) |
| `esc_menu` | CALL | 0x534484 |  | read | Escape menu overlay |
| `waiting_textbox` | CALL | 0x53448B |  | read | "waiting for players" box |
| `textbox` | CALL | 0x534492 |  | read | a text box drawn by the runtime, no text seen in a local match |
| `textbox.text` | TEXT | 0x534ECB |  | read |  |
| `tail_a` | CALL | 0x534498 |  | read | unidentified end-of-frame step |
| `tail_b` | CALL | 0x53449E |  | read | unidentified end-of-frame step |

## weapon panel

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `weapon_panel.draw` | SCREEN_BITMAP | 0x569628 |  | read | the panel image |
| `weapon_panel.sprite_a` | SCREEN_SPRITE | 0x569701 |  | read |  |
| `weapon_panel.sprite_b` | SCREEN_SPRITE | 0x56971D |  | read |  |

## top of the screen and other team entity pieces

| Site | Kind | Address | Fixed size | Status | Draws |
|---|---|---|---|---|---|
| `stopwatch.icon` | SCREEN_SPRITE | 0x5533F1 | tl | read | sprite at the top left with a "%02d:%02d.%02d" time |
| `stopwatch.text` | TEXT | 0x5534C5 |  | read |  |
| `stopwatch.draw` | SCREEN_BITMAP | 0x5534EB | tl | read |  |
| `comment.text` | TEXT | 0x553573 |  | seen | commentary line at the top middle ("Worm 1 is next") |
| `comment.draw` | SCREEN_BITMAP | 0x5535CD | tc | seen |  |
| `team_b.text` | TEXT | 0x554FA2 |  | read | unidentified world label |
| `team_b.draw` | BITMAP | 0x554FC9 |  | read |  |
| `team_c.draw` | SCREEN_BITMAP | 0x556A27 |  | read | unidentified screen bitmap |
| `team_c.sprite_a` | SPRITE | 0x556B2C |  | read |  |
| `team_c.sprite_b` | SPRITE | 0x556BF9 |  | read |  |
| `team_c.bitmap` | BITMAP | 0x556C3C |  | read |  |
| `team_c.sprite_c` | SPRITE | 0x556CED |  | read |  |
| `turn_start.text` | TEXT | 0x558CAD |  | seen | second top line at turn start ("Player One : 5 Sec") |
| `turn_start.draw` | SCREEN_BITMAP | 0x558CE3 | tc | seen |  |
