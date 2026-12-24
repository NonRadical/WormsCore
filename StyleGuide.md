# C++ style guide for coding agents

Follow this for all C++ you write or change in this codebase. When you touch old code that does not follow it, convert what you touch.

## Comments

- Comment a function only when its name does not already say what it does. Delete comments that restate the name.
- Keep the comments that carry something the code cannot: a reason, a unit, a return code, an address or offset.
- A comment is one short sentence on one line. Never wrap a sentence onto a second line.
- Several sentences go on several lines, one sentence each.
- Write `//` with no space after it, start with a capital letter and end with a full stop.
- Section headers and trailing comments use the same form.

```cpp
//Returns the number of points, 0 when there is no flight.
//Call on the game's thread.
int PlanFlight(int X, int Y, FPoint* Points, int Capacity);

int MaxFallSpeed = 0x80000; //Landing at this speed or more hurts.
```

Not this:

```cpp
// Plan the flight.
// returns the number of points (0 when there is no flight); call this
// on the game's thread
int plan_flight(int x, int y, Point* points, int capacity);
```

## Names

Names follow Epic's C++ coding standard for Unreal Engine:
https://dev.epicgames.com/documentation/unreal-engine/epic-cplusplus-coding-standard-for-unreal-engine

The parts that matter here:

| What | Rule | Example |
| --- | --- | --- |
| Everything | PascalCase, no underscores | `MaxFallSpeed`, `ReachFrom` |
| Structs and classes | `F` prefix | `FMap`, `FLink` |
| Enums | `E` prefix, PascalCase values | `ELinkKind::LethalFall` |
| Templates | `T` prefix | `TGrid<T>` |
| Interfaces | `I` prefix | `IOverlay` |
| Booleans | `b` prefix | `bWet`, `bCanTakeLethalDrops` |
| Function pointer typedefs | `F` prefix | `FOverlayCallback` |
| Locals and parameters | PascalCase, also single letters | `X`, `Y`, `I`, `Count` |
| Constants | PascalCase, not ALL_CAPS | `MineZonePercent` |
| Namespaces | PascalCase | `Nav` |
| Macros | ALL_CAPS with underscores | `WKNAV_API` |

- Use `enum class` when the values are not used as numbers.
- When the values are bit flags, array indices or plain integers, use a plain enum inside a namespace: `namespace ECell { enum Type { Solid, Free, Stand }; }`.
- Functions that return a bool read as a question (`IsFree`, `Closed`) and take no `b` prefix.
- When PascalCase makes a constant collide with a local, a member or a function, give the constant a suffix that says what it is: `SessionAddress`, `EntityXOffset`, `WormShapeIndex`.
- Do not pick a name that is a Windows macro or API (`near`, `far`, `min`, `max`, `small`, `Escape`, `Rectangle`, `LoadImage`). Name a hook replacement after what it replaces: `HookedSetWindowPos`.

## What keeps its name

These are contracts with something outside the source file, so a rename breaks them:

- Exported functions and data that other code finds by name (`GetProcAddress`, scripts, tools).
- Names of functions looked up in other modules by string.
- Text in string literals: log lines, registry values, file names, command line arguments, JSON keys.
- Operating system, CRT, standard library and third party identifiers, and the members of their types.
- File names.

Types and fields in a public header do follow the guide (`FWkNavFlight`, `LandX`, `bByGround`), because a rename there does not change the binary layout. Convert the header first, then every user of it.

## What the guide does not change

Formatting stays as the file has it: indentation, brace placement, line length. The guide covers comments and names only.

## Converting existing code

1. Save a copy of the files and, if the old code builds, keep its build output for comparison.
2. Convert shared headers first, so every file that uses them converts against the final names.
3. Rename with a whole-word map applied to code only, never inside string literals. Fix what the compiler reports.
4. Rename symbols used from inline assembly in the assembly too.
5. Rework the comments by hand, file by file.
6. Check that behaviour is unchanged:
   - the build has no errors and no new warnings,
   - the string literals are the same before and after,
   - the list of exports is the same,
   - where practical, the compiled code matches the old build apart from symbol names and timestamps,
   - the module's tests pass.
7. Update documentation that mentions the old names.
