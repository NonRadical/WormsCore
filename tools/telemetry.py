"""Match telemetry for the AI pack: keeps what each match's TELEMETRY log lines say and prints figures from them.

  telemetry.py add [log] [--map name] [--note text]   store the last match in the log (default: the game's wkLua.log)
  telemetry.py report [--last n] [--map name] [--turns]  history, distance per worm, weapon use, skipped and wasted turns
  telemetry.py clear                                   forget every stored match

Matches are kept in telemetry/matches.jsonl at the root of the workspace (not in git).
A skipped turn used no weapon. A turn with no effect used one but hurt nobody, collected nothing and either ended within NEAR px of its start or failed.
"""
import argparse
import datetime
import json
import os
import re
import sys
from collections import Counter, defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import config

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STORE = os.path.join(ROOT, "telemetry", "matches.jsonl")
NEAR = 25  # A turn that ends this near its start did not move the worm.
PASSIVE = {"skip_go", "parachute"}  # Uses that are not an act by themselves.
ATTACKS = {"bazooka", "grenade", "dynamite", "mine", "homing_missile", "cluster_bomb", "shotgun"}


def fields(text):
    out = {}
    for key, value in re.findall(r"(\w+)=(\S+)", text):
        out[key] = int(value) if re.fullmatch(r"-?\d+", value) else value
    return out


def last_match(path):
    """The lines of the last build's part of a log."""
    with open(path, encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    start = 0
    for i, line in enumerate(lines):
        if "wkLua build" in line:
            start = i
    return lines[start:]


def parse(lines):
    match = {"turns": [], "deaths": [], "ended": False}
    turns = {}
    for line in lines:
        if "replay recorder: completed" in line:
            match["ended"] = True
        at = line.find("TELEMETRY ")
        if at < 0:
            continue
        kind, _, rest = line[at + 10:].partition(" ")
        data = fields(rest)
        if kind == "match":
            match.update(ai=data.get("ai"), size=data.get("map"))
            continue
        if kind == "death":
            match["deaths"].append(data)
            continue
        turn = turns.setdefault(data.get("turn"), {"turn": data.get("turn"), "uses": []})
        if kind == "start":
            turn.update(worm=data["worm"], team=str(data["team"]), hp=data["hp"], teams=str(data["teams"]))
        elif kind == "use":
            turn["uses"].append(data["weapon"])
        elif kind == "turn":
            turn.update({k: data[k] for k in ("outcome", "action", "walked", "travelled", "net", "frames") if k in data})
        elif kind == "after":
            turn["after"] = {k: v for k, v in data.items() if k != "turn"}
    # A turn the log stops in the middle of has no outcome and is left out.
    match["turns"] = [turns[n] for n in sorted(turns) if "outcome" in turns[n]]
    alive = Counter()
    started = [turns[n] for n in sorted(turns) if "teams" in turns[n]]
    if started:
        last = started[-1]
        for part in last.get("teams", "").split(","):
            bits = part.split(":")
            if len(bits) == 3:
                alive[bits[0]] = int(bits[1])
        for death in match["deaths"]:
            if death.get("turn") == last["turn"]:
                alive[str(death["team"])] -= 1
    left = [team for team, count in alive.items() if count > 0]
    match["winner"] = left[0] if len(left) == 1 else ("draw" if not left and alive else "-")
    return match


def acts(turn):
    return [use for use in turn["uses"] if use not in PASSIVE]


def skipped(turn):
    return not acts(turn)


def no_effect(turn):
    """Used something, changed nothing. None when the turn's outcome is not known (the match's last turn)."""
    if skipped(turn):
        return False
    after = turn.get("after")
    if after is None:
        return None
    gained = after["enemy_damage"] + after["kills"] + after["crates"] + after["healed"]
    return gained == 0 and (turn.get("net", 0) < NEAR or turn.get("outcome") == "FAIL")


def missed(turn):
    after = turn.get("after")
    return bool(after) and any(use in ATTACKS for use in turn["uses"]) and after["enemy_damage"] == 0 and after["kills"] == 0


def load():
    if not os.path.exists(STORE):
        return []
    with open(STORE, encoding="utf-8") as f:
        return [json.loads(line) for line in f if line.strip()]


def add(args):
    path = args.log or os.path.join(config.GAME_DIR, "wkLua.log")
    match = parse(last_match(path))
    if not match["turns"]:
        print("no TELEMETRY lines in the last match of " + path)
        return 1
    match["map"] = args.map or match.get("size") or "-"
    match["note"] = args.note or ""
    match["when"] = datetime.datetime.fromtimestamp(os.path.getmtime(path)).strftime("%Y-%m-%d %H:%M")
    os.makedirs(os.path.dirname(STORE), exist_ok=True)
    with open(STORE, "a", encoding="utf-8") as f:
        f.write(json.dumps(match) + "\n")
    print("match %d stored: %s, %d turns" % (len(load()), match["map"], len(match["turns"])))
    return 0


def table(rows, head):
    widths = [max(len(str(row[i])) for row in [head] + rows) for i in range(len(head))]
    for row in [head] + rows:
        print("  " + "  ".join(str(cell).ljust(widths[i]) for i, cell in enumerate(row)).rstrip())


def share(part, whole):
    return "%d (%d%%)" % (part, round(100 * part / whole)) if whole else "0"


def report(args):
    matches = [(i + 1, m) for i, m in enumerate(load())]
    if args.map:
        matches = [(i, m) for i, m in matches if m["map"] == args.map]
    if args.last:
        matches = matches[-args.last:]
    if not matches:
        print("no matches stored")
        return 0

    print("Match history")
    rows = []
    for number, m in matches:
        turns = m["turns"]
        outcomes = Counter(t.get("outcome", "?") for t in turns)
        rows.append([number, m["when"], m["map"], m.get("ai", "-"), len(turns), "yes" if m["ended"] else "no", m["winner"], outcomes["PASS"], outcomes["FAIL"], outcomes["IDLE"],
                     sum(skipped(t) for t in turns), sum(no_effect(t) is True for t in turns), sum(missed(t) for t in turns),
                     sum(t.get("after", {}).get("enemy_damage", 0) for t in turns), sum(t.get("after", {}).get("ally_damage", 0) + t.get("after", {}).get("self_damage", 0) for t in turns)])
    table(rows, ["#", "when", "map", "ai", "turns", "ended", "winner", "pass", "fail", "idle", "skipped", "no effect", "missed", "damage", "own damage"])

    turns = [t for _, m in matches for t in m["turns"]]
    total = len(turns)
    print("\nTurns: %d in %d matches" % (total, len(matches)))
    print("  skipped (no weapon used): " + share(sum(skipped(t) for t in turns), total))
    print("  no effect (something used, nobody hurt, nothing collected, and under %d px from the start or the action failed): %s" % (NEAR, share(sum(no_effect(t) is True for t in turns), total)))
    print("  attacks that hurt no enemy: " + share(sum(missed(t) for t in turns), sum(any(u in ATTACKS for u in t["uses"]) for t in turns)))

    print("\nDistance travelled per turn, by worm (px along the way; teleports not counted)")
    by_worm = defaultdict(list)
    for t in turns:
        by_worm[(t.get("team", "?"), t.get("worm", 0))].append(t.get("travelled", 0))
    rows = [[team, worm, len(d), round(sum(d) / len(d)), max(d)] for (team, worm), d in sorted(by_worm.items())]
    every = [d for ds in by_worm.values() for d in ds]
    rows.append(["all", "", len(every), round(sum(every) / len(every)), max(every)])
    table(rows, ["team", "worm", "turns", "average", "most"])

    print("\nWeapon use (skip_go left out)")
    uses = Counter(u for t in turns for u in t["uses"] if u != "skip_go")
    hits = Counter()
    for t in turns:
        after = t.get("after")
        if after and (after["enemy_damage"] or after["kills"]):
            for u in set(t["uses"]):
                hits[u] += 1
    whole = sum(uses.values())
    table([[name, count, "%d%%" % round(100 * count / whole), hits[name]] for name, count in uses.most_common()], ["weapon", "uses", "share", "turns it hurt an enemy"])

    print("\nActions chosen")
    actions = Counter(t.get("action", "?") for t in turns)
    failed = Counter(t.get("action", "?") for t in turns if t.get("outcome") == "FAIL")
    wasted = Counter(t.get("action", "?") for t in turns if no_effect(t) is True)
    table([[name, count, failed[name], wasted[name]] for name, count in actions.most_common()], ["action", "turns", "failed", "no effect"])

    if args.turns:
        for number, m in matches:
            print("\nMatch %d turns" % number)
            rows = []
            for t in m["turns"]:
                a = t.get("after", {})
                flag = "skipped" if skipped(t) else "no effect" if no_effect(t) is True else "missed" if missed(t) else ""
                rows.append([t["turn"], t.get("team", "?"), t.get("worm", "?"), t.get("hp", "?"), t.get("outcome", "?"), t.get("action", "?"), ",".join(t["uses"]) or "-", t.get("travelled", 0), t.get("net", 0),
                             a.get("enemy_damage", "?"), a.get("ally_damage", "?"), a.get("self_damage", "?"), a.get("kills", "?"), a.get("crates", "?"), flag])
            table(rows, ["turn", "team", "worm", "hp", "outcome", "action", "used", "travelled", "net", "dmg", "ally", "self", "kills", "crates", ""])
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    a = sub.add_parser("add")
    a.add_argument("log", nargs="?")
    a.add_argument("--map")
    a.add_argument("--note")
    r = sub.add_parser("report")
    r.add_argument("--last", type=int)
    r.add_argument("--map")
    r.add_argument("--turns", action="store_true")
    sub.add_parser("clear")
    args = parser.parse_args()
    if args.command == "add":
        return add(args)
    if args.command == "report":
        return report(args)
    if os.path.exists(STORE):
        os.remove(STORE)
    print("cleared")
    return 0


if __name__ == "__main__":
    sys.exit(main())
