"""Report terminal score strength from seat-swapped sparring replays."""
import argparse
import json
from collections import Counter
from pathlib import Path

from report_sparring import load_match, mean
from run_sparring import OPPONENTS, ROOT, STYLES, map_pool
from engine.match import summarize


def paired_results(player, rival, seeds, results):
    score_legs, score_pairs, official_pairs = Counter(), Counter(), Counter()
    game_reasons, match_reasons = Counter(), Counter()
    margins = []
    errors = [0, 0]
    records = []
    for index, seed in enumerate(seeds):
        style = STYLES[index % len(STYLES)]
        games, replay = load_match(results, seed, player, rival, style)
        result = summarize(games)
        legs = []
        for game in games:
            seat = game["seats"].index(0)
            leg = game["result"]
            margin = None
            if leg["status"] == "normal":
                margin = leg["score"][seat] - leg["score"][1 - seat]
                margins.append(margin)
                score_legs["wins" if margin > 0 else "losses" if margin < 0 else "ties"] += 1
            else:
                score_legs["technical"] += 1
            errors[0] += leg["errors"][seat]
            errors[1] += leg["errors"][1 - seat]
            winner = None if leg["winner"] is None else game["seats"][leg["winner"]]
            game_reasons[leg["reason"] + "/" + outcome(winner)] += 1
            legs.append({"seat": seat, "margin": margin, "winner": winner, "reason": leg["reason"]})
        pair_margins = [leg["margin"] for leg in legs if leg["margin"] is not None]
        pair_margin = sum(pair_margins) if len(pair_margins) == 2 else None
        worst_seat_margin = min(pair_margins) if pair_margin is not None else None
        if pair_margin is None:
            score_pairs["technical"] += 1
        else:
            wins, losses = sum(m > 0 for m in pair_margins), sum(m < 0 for m in pair_margins)
            score_pairs[f"{wins}-{losses}"] += 1
        official_pairs[f'{result["wins"][0]}-{result["wins"][1]}'] += 1
        match_reasons[result["reason"] + "/" + outcome(result["winner"])] += 1
        records.append({"seed": seed, "style": style, "replay": f"record/{replay}",
                        "legs": legs, "aggregate_score_margin": pair_margin,
                        "worst_seat_margin": worst_seat_margin,
                        "winner": result["winner"], "reason": result["reason"]})
    seat_lows = [record["worst_seat_margin"] for record in records
                 if record["worst_seat_margin"] is not None]
    return {
        "score_legs": dict(score_legs), "score_pairs": dict(score_pairs),
        "official_pairs": dict(official_pairs), "game_reasons_by_outcome": dict(game_reasons),
        "match_reasons_by_outcome": dict(match_reasons), "mean_leg_margin": mean(sum(margins), len(margins)),
        "minimum_worst_seat_margin": min(seat_lows, default=None),
        "errors": {"player": errors[0], "opponent": errors[1]}, "matches": records,
    }


def outcome(winner):
    return {0: "win", 1: "loss", None: "no_winner"}[winner]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("players", nargs="+")
    parser.add_argument("--opponents", nargs="+", default=OPPONENTS)
    parser.add_argument("--skip-per-style", type=int, default=0, choices=range(20))
    parser.add_argument("--maps-per-style", type=int, default=1, choices=range(1, 21))
    parser.add_argument("--results", type=Path, action="append")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    names = [*args.players, *args.opponents]
    if len(set(names)) != len(names) or any(Path(name).name != name or name == ".." for name in names):
        parser.error("players and opponents must be distinct bot directory names")
    results = args.results or [ROOT / "build" / "platform-prelim" / "sparring" / "results"]
    try:
        seeds = map_pool(args.maps_per_style + args.skip_per_style)[len(STYLES) * args.skip_per_style:]
        report = {player: {rival: paired_results(player, rival, seeds, results)
                           for rival in args.opponents} for player in args.players}
        output = json.dumps(report, ensure_ascii=False, indent=2) + "\n"
        if args.output is None:
            print(output, end="")
        else:
            args.output.write_text(output, encoding="utf-8")
    except (KeyError, OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
