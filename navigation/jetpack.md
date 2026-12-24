# The jet pack in WA 3.8.1

Read from `WA.exe` by disassembly only (addresses as linked at 0x400000). Not yet checked against a running match.

## Code

| Address | What |
| --- | --- |
| 0x513980 | Setup, called when the worm enters state 0x78 (case 0x14 of the state table at 0x50F484). Clears the thruster levels and loads the fuel. |
| 0x513D90 | Control, once a frame from the worm's input routine 0x514AC0 (table 0x514D84, states 0x78 to 0x7D). Turns held keys into thrust and caps the speed. |
| 0x513C50 | Frame work, from the worm's frame routine 0x515650. Burns fuel, lets the thruster levels die down, picks the sprite. |
| 0x513B40 | Starts and stops the two flame sounds from the thruster levels. |
| 0x513A90, 0x5139E0 | Draw the two flames. |

## Worm fields

| Offset | What |
| --- | --- |
| +0x44 | State, 0x78 while the jet pack is on |
| +0x90, +0x94 | Speed x, y (16.16 pixels per frame) |
| +0x1D4, +0x1DC, +0x1E0 | Up, left, right held this frame |
| +0x1A8 | Facing, -1 or +1 |
| +0x220 | Fuel (16.16) |
| +0x224, +0x228 | Lean of the sprite and its target (plus or minus 0x38000) |
| +0x22C | Side thruster level, 0 to 0x10000 |
| +0x230 | Up thruster level, 0 to 0x10000 |

## Rules

- Fuel at the start is the byte at `[world+0x510]+0x7098`, shifted to 16.16. That is the jet pack's weapon entry (slot 62, entries of 0x1D0 bytes) at +0x38. 0 means unlimited: the counter then runs up instead of down.
- Thrust is a multiple of gravity (`[collision manager+0x22C]`, 0x3D70 = 0.24 pixels per frame per frame):
  - Up held: 5/3 of gravity upward (0.40). Against gravity that leaves a climb of 0.16 per frame.
  - Left or right held (not both): 5/6 of gravity sideways (0.20). It also turns the worm to face that way.
  - There is no downward thrust: letting go of up is the only way down.
- Speed cap: after the thrust, x and y speed are each held within plus or minus `[GameInfo+0xD980]`, when that is not 0. It was 0x50000 (5 pixels per frame) in a quick game. So a worm with the pack on never sinks faster than 5 pixels per frame, under the 8 that hurts.
- Thruster levels: a held key adds 0x4CCC (0.3) to its level each frame, up to 0x10000. Each frame the level then falls back by 0x1999 (0.1) or a tenth of itself, whichever is more.
- Fuel burn: each frame the fuel drops by (side level + up level) / 10. One thruster held costs about 0.1 fuel a frame, both about 0.2. Coasting and sinking cost nothing.
- Hovering needs up held 3 frames in 5, which keeps the up level near full, so hovering costs about the same 0.1 a frame.
- Fuel at or under 0 sets the worm back to state 0x65 (the ordinary one) in the air, so it falls from there.
- With 30 fuel that is about 300 frames of one thruster.

## Not looked at yet

- What contact with land does in state 0x78 (bounce, slide, when the worm counts as landed). This is in the worm's frame routine 0x515650 and the general movement code.
- Whether anything slows a flying worm besides the cap (no drag was seen in the jet pack code itself).
- How the pack is switched off by the player, and what firing a weapon from it does.

## What the navigation query assumes

`Nav::Fly` (`wkNav/src/air.h`) does not simulate the flight. It searches the air mesh (rectangles of positions where the worm fits with 2 pixels to spare), pulls the string tight through the portals it passed, and charges fuel by the leg:

- A straight leg costs its distance across or its climb in pixels, whichever is more. Sinking straight down is free.
- A pixel of cost is burn / cruise speed in fuel. The cruise speed is taken as half the cap (2.5 pixels per frame) to allow for speeding up and braking, which gives 0.04 fuel a pixel.
- 3 fuel is kept back for take-off and landing.
- Take-off is straight up from where the worm stands to the first clear position; a landing sinks straight down (at most 32 pixels) onto a standing position.

The measure was chosen so that straight legs are the cheapest: that is what makes a pulled string the answer. It charges a glide (drifting sideways while sinking) like level flight, though by the rules above a glide burns nothing. So it is on the careful side: a 300 pixel climb comes to about 7.5 fuel by the rules, 15 by the estimate, and a flier that climbs and then coasts would use less still. The numbers are fields of `Nav::FJetpack`.

Time: a leg takes its cost in pixels at the cruise speed, and a leg that only sinks takes its drop at the speed cap. No time is added for starting the pack or for landing.

Checked in a match: the fuel read from the game was 30 and the speed cap 5.00 pixels per frame.

The search keeps one best way through each portal, so now and then it picks a slightly worse row of portals. Against a pixel by pixel flood of the same measure on the sample level the costs came out 1 to 6 percent high on average, 16 percent at worst, and never lower than possible.

## Seen in test flights (wkTest `flight` scenario)

- An idle worm is in state 0x67 (weapon out), not 0x65.
- Pressing up and sideways while standing against a wall pins the worm: speed 0, fuel burning. Take off straight up.
- A worm resting on the ground stays in state 0x78 until it is set back; free fall burns nothing.
- Powered flight burns about 0.19 fuel a frame (both thrusters mostly on); `Nav::FJetpack::Burn` uses that.
- Take-off uses about 1 fuel and the landing 3.5 to 5.6, so the reserve is 6. With that, 4 of 30 flights used more than planned, by 4.8 at most.
- One flight ran dry beside its landing: it overshot a corner into a shaft by 29 px, came in low, touched the slope and stood pinned with the up thruster on. The pilot now brakes sideways speed before corners, flies straight at the approach point when off the path, and treats "not moving in flight" as a state of its own. Since then the furthest a flight strayed from its path in 30 runs was 8.4 px.
