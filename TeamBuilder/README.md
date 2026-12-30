# Worm Team Builder

A small Windows app for putting together a worm team: the roster, each worm's name, stats, hat and voice lines. It writes a team folder that the `wkSkin` module reads. You do not need the game or the mods installed to build a team.

## Build

Needs the .NET 9 SDK (or newer) on Windows.

```powershell
cd TeamBuilder
dotnet build -c Release
```

The app is `bin\Release\net9.0-windows\WormTeamBuilder.exe`.

Optional, for the hat preview on a worm: run `python gen_preview.py` once before building. It reads the standing worm's picture from your installed game (folder from `config.json` at the repository root; needs Python with numpy and Pillow) and writes `preview\worm.png` and `worm.json`, which the build copies beside the exe. The picture is the game's art, so it is not in the repository. Without it the hat box shows the hat alone. To run it without building first: `dotnet run -c Release`.

To hand the app to someone who has no .NET installed, publish one self-contained exe:

```powershell
dotnet publish -c Release -r win-x64 --self-contained -p:PublishSingleFile=true
```

It lands in `bin\Release\net9.0-windows\win-x64\publish\`.

## Using it

A team is a folder. `New` makes one in a folder you pick, `Open` loads an existing one. Every change is saved a moment after you make it, so there is no save button.

- **Team bar (top):** team name (16 characters at most), author, and whether a player or the computer (level 1 to 5) plays it.
- **Roster (left):** add, remove and reorder worms, 8 at most. Click a worm to edit it. `Team voice` shows the team's own voice lines instead.
- **Worm (middle):** name, stats, hat (shown on a standing worm at the game's pixel size, following the head size), head size, and whether the worm says the team's line where it has none of its own.
- **Image bin (right):** drop PNG files in. Drag one onto a worm in the roster, or onto the hat box, to make it that worm's hat. Delete removes the file from the team.
- **Voice bin (right):** drop WAV files in. Drag them onto a line (jump, ow, fire, watch this, ...) of the worm or team you are editing. Double click plays a sound, Delete removes the file from the team.
- **Volume (bottom right):** how loud sounds play in the app. It changes nothing in the team.

You can also drop files from Explorer straight onto a line or a hat box; they go into the bin first.

### Stats

Each worm has three stats from 0 to 100:

- **Int:** skill with most weapons.
- **Str:** health (100 to 150) and resistance to being knocked about.
- **Agi:** how far the worm gets in a turn, and skill with melee and thrown weapons.

The roster shares one pool of 180 points a worm (720 for four worms). A slider stops when the pool is empty, so lower one stat to raise another. A team opened with more or fewer points than the pool is shown as it is; the game scales all of a roster's stats to the pool either way.

### Voice lines

- A line with several sounds plays one at random each time.
- A worm's own lines win over the team's. Where a worm has none, it says the team's line only if its box is ticked, otherwise it is silent.
- The team is silent on lines it does not set, unless `Use the game's own voice for lines not set here` is ticked.
- `Bank` is optional: the name of a folder of sounds with the game's own file names, or of one of the game's voices (`Scouser`, `Russian`, ...).
- Sounds should be PCM WAV files, the format the game plays.

## Sharing a team

- `Export zip` writes the team folder as a zip to send to whoever runs the game.
- `Install to game` copies the folder into a game's `User\Teams`. It asks for the Worms Armageddon folder the first time.

To install a zip by hand, unpack it so the folder sits at `<game>\User\Teams\<team folder>\team.json`.

## What it writes

```
<team folder>\
  team.json       name, author, cpu, voice, fallback_to_game_voice
  roster.json     worms in order: name, hat, head_size, stats, voice, fallback_to_team_voice
  assets\hats\    the image bin (PNG)
  assets\voices\  the voice bin (WAV)
```

Members of the two JSON files that the app does not know are kept as they are. A team made by hand with `assets\voice` instead of `assets\voices` keeps that folder.

The app's own settings (last team, game folder, volume) are in `settings.json` beside the exe.

## Source

- `Model.cs` - the team data and how it is read and written (`Team`, `Worm`, `VoiceSet`, `LineSlot`).
- `MainWindow.xaml`, `MainWindow.xaml.cs` - the window, drag and drop, playback, export and install.
- `App.xaml` - uses the system's light or dark theme.

## Limits

- Images are only used as hats so far.
- Changing the volume affects the next sound played, not one already playing, and only 8 or 16 bit PCM WAVs are scaled.
