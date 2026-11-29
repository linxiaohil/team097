"""Summarize the serial sparring benchmark and verify its replay references."""
import argparse
import json
from dataclasses import dataclass, field
from pathlib import Path
from statistics import median

from run_sparring import OPPONENTS, ROOT, STYLES, map_pool
from engine.match import summarize


@dataclass
class Totals:
    games: int = 0
    wins: int = 0
    losses: int = 0
    pending: int = 0
    normal: int = 0
    margin: int = 0
    errors: int = 0
    request_us: list = field(default_factory=list)
    gains: list = field(default_factory=list)
    cuts: int = 0
    cuts_suffered: int = 0
    downs: int = 0
    stolen: int = 0
    early_stolen: int = 0
    first_steals: list = field(default_factory=list)

    def summary(self):
        times = sorted(self.request_us)
        return {
            "games": self.games, "wins": self.wins, "losses": self.losses,
            "pending": self.pending, "normal_games": self.normal, "errors": self.errors,
            "mean_margin": mean(self.margin, self.normal),
            "mean_reply_ms": mean(sum(times), len(times) * 1000),
            "p95_reply_ms": times[(95 * len(times) - 1) // 100] / 1000 if times else None,
            "closes": len(self.gains), "closes_per_game": mean(len(self.gains), self.games),
            "mean_close_gain": mean(sum(self.gains), len(self.gains)),
            "median_close_gain": median(self.gains) if self.gains else None,
            "cuts": self.cuts, "cuts_suffered": self.cuts_suffered, "downs": self.downs,
            "enemy_cells_stolen": self.stolen, "enemy_cells_stolen_early": self.early_stolen,
            "games_with_steals": len(self.first_steals),
            "median_first_steal_turn": median(self.first_steals) if self.first_steals else None,
        }


def mean(total, count):
    return round(total / count, 3) if count else None


def require(condition, message):
    if not condition:
        raise ValueError(message)


def load_match(results, seed, player, rival, style):
    filename = f"{player}_{rival}_{seed}.json"
    paths = [p for root in results for p in [root / filename, *sorted(root.glob(f"*/{filename}"))]
             if p.is_file()]
    require(paths, f"missing result: {filename}")
    rows = [json.loads(path.read_bytes()) for path in dict.fromkeys(paths)]
    row = rows[0]
    require(all(entry == row for entry in rows), f"ambiguous results: {filename}; select --results directories")
    require(row["seed"] == seed and row["players"] == [player, rival],
            f"incorrect summary metadata: {filename}")
    name = row["replay"]
    require(Path(name).name == name, f"invalid replay filename: {name}")
    record = json.loads((ROOT / "record" / name).read_bytes())
    require(record["format"] == "beam-match-v1" and record["map"]["style"] == style and
            record["map"]["seed"] == seed and record["build_errors"] == [None, None],
            f"incorrect replay metadata: {name}")
    require(all(record[key] == row[key] for key in ("seed", "players", "result")),
            f"replay and summary differ: {name}")
    require([game["seats"] for game in record["games"]] == [[0, 1], [1, 0]] and
            summarize(record["games"]) == row["result"] and len(row["games"]) == 2,
            f"invalid seats or aggregate result: {name}")
    for game, brief in zip(record["games"], row["games"]):
        frames = game["frames"]
        require(game["seats"] == brief["seats"] and game["result"] == brief["result"] and
                brief["turns"] == len(frames) - 1 and
                all(f["turn"] == i for i, f in enumerate(frames)) and
                frames[-1]["score"] == game["result"]["score"], f"inconsistent game: {name}")
    return record["games"], name


def record_game(game, players, early_turns):
    result = game["result"]
    totals = [players[i] for i in game["seats"]]
    for seat, stats in enumerate(totals):
        stats.games += 1
        stats.errors += result["errors"][seat]
        if result["winner"] is None:
            if result["reason"] == "double_loss":
                stats.losses += 1
            else:
                stats.pending += 1
        elif result["winner"] == seat:
            stats.wins += 1
        else:
            stats.losses += 1
        if result["status"] == "normal":
            stats.normal += 1
            stats.margin += result["score"][seat] - result["score"][1 - seat]
    first = [None, None]
    frames = game["frames"]
    for i, frame in enumerate(frames[1:], 1):
        for seat, reply in enumerate(frame["replies"]):
            totals[seat].request_us.append(reply["us"])
        closing = set()
        for event in frame["events"]:
            kind, seat = event["t"], event.get("s")
            if kind == "close":
                totals[seat].gains.append(event["gain"])
                closing.add(seat)
            elif kind == "cut":
                totals[seat].cuts += 1
            elif kind == "down":
                totals[seat].downs += 1
                totals[seat].cuts_suffered += event["cause"] in ("cut", "restart_cut")
        for seat in closing:
            stats = totals[seat]
            us, them = str(seat), str(1 - seat)
            stolen = sum(old == them and new == us
                         for before, after in zip(frames[i - 1]["owner"], frame["owner"])
                         for old, new in zip(before, after))
            stats.stolen += stolen
            if i <= early_turns:
                stats.early_stolen += stolen
            if stolen and first[seat] is None:
                first[seat] = i
    if "unsettled" in game:
        for stats, reply in zip(totals, game["unsettled"]["replies"]):
            stats.request_us.append(reply["us"])
    for stats, turn in zip(totals, first):
        if turn is not None:
            stats.first_steals.append(turn)


def report(players, seeds, results, early_turns, opponents=OPPONENTS):
    summaries, replays = {}, []
    for player in players:
        summaries[player] = {}
        for rival in opponents:
            stats = [Totals(), Totals()]
            for i, seed in enumerate(seeds):
                style = STYLES[i % len(STYLES)]
                games, name = load_match(results, seed, player, rival, style)
                for game in games:
                    record_game(game, stats, early_turns)
                replays.append(name)
            summaries[player][rival] = {"player": stats[0].summary(), "opponent": stats[1].summary()}
    return {
        "maps": [{"seed": seed, "style": STYLES[i % len(STYLES)]} for i, seed in enumerate(seeds)],
        "early_turns": early_turns, "comparisons": summaries, "replays": replays,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("players", nargs="+")
    parser.add_argument("--opponents", nargs="+", default=OPPONENTS)
    parser.add_argument("--skip-per-style", type=int, default=0, choices=range(20))
    parser.add_argument("--maps-per-style", type=int, default=1, choices=range(1, 21))
    parser.add_argument("--early-turns", type=int, default=100)
    parser.add_argument("--results", type=Path, action="append",
                        help="folder with result rows or their subdirectories (repeatable)")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if len(args.players) != len(set(args.players)) or any(Path(n).name != n for n in args.players):
        parser.error("specify distinct player directory names")
    if args.early_turns < 1:
        parser.error("--early-turns must be positive")
    results = args.results or [ROOT / "build" / "platform-prelim" / "sparring" / "results"]
    try:
        seeds = map_pool(args.maps_per_style + args.skip_per_style)[len(STYLES) * args.skip_per_style:]
        output = report(args.players, seeds, results, args.early_turns, args.opponents)
        encoded = json.dumps(output, ensure_ascii=False, indent=2) + "\n"
        if args.output:
            args.output.write_text(encoded, encoding="utf-8")
        else:
            print(encoded, end="")
    except (OSError, ValueError, KeyError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
