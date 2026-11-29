"""Estimate how often an exposed opposing contour survives for k more turns."""

import json
from collections import defaultdict
from pathlib import Path


BOT = Path(__file__).resolve().parent
ROOT = BOT.parents[1]
DOCS = ROOT / "bots/team097/docs"
HORIZON = 10


def bucket(value, bounds):
    return sum(value > bound for bound in bounds)


def observations(path):
    replay = json.loads(path.read_bytes())
    board = replay["map"]
    terrain = board["terrain"]
    calib = board["calib"]
    boosts = {tuple(c) for zone in board["boost_zones"] for c in zone["cells"]}
    for game in replay["games"]:
        if game["result"]["status"] != "normal":
            continue
        frames = game["frames"]
        next_end = [len(frames), len(frames)]
        ends = []
        for i in range(len(frames) - 1, -1, -1):
            ends.append(next_end.copy())
            for event in frames[i]["events"]:
                if event["t"] in ("close", "down"):
                    next_end[event["s"]] = i
        ends.reverse()
        for i in range(1, len(frames) - HORIZON, 4):
            frame = frames[i]
            contour = "".join(frame["contour"])
            owner = "".join(frame["owner"])
            for s, beam in enumerate(frame["beams"]):
                if not beam["alive"]:
                    continue
                us, rival = str(s), str(1 - s)
                length = contour.count(us)
                if length == 0:
                    continue
                invaded = 0
                rx, ry = calib[1 - s]
                for k, ch in enumerate(contour):
                    if ch == us and owner[k] == rival:
                        x, y = k % 41, k // 41
                        if abs(x - rx) > 1 or abs(y - ry) > 1:
                            invaded += 3 if terrain[y][x] == "*" else 1
                x, y = beam["x"], beam["y"]
                heading = {"U": (0, -1), "D": (0, 1), "L": (-1, 0), "R": (1, 0)}[beam["dir"]]
                can_close = False
                for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):
                    if (-dx, -dy) == heading:
                        continue
                    for d in range(1, (3 if (x, y) in boosts else 2)):
                        cx, cy = x + dx * d, y + dy * d
                        if not (0 <= cx < 41 and 0 <= cy < 41):
                            break
                        if terrain[cy][cx] == "#" or contour[cy * 41 + cx] == us:
                            break
                        if owner[cy * 41 + cx] == us:
                            can_close = True
                            break
                key = (bucket(length, (6, 15, 30)), bucket(invaded, (0, 4, 12)), int(can_close))
                yield key, min(HORIZON, ends[i][s] - i - 1)


def source_replays():
    league = json.loads((DOCS / "v3-matches/results.json").read_bytes())
    # Use the same historical map subset for each of the four opponents.
    seeds = league["seeds"][::2][:16]
    all_results = [(row["seed"], row["replay"]) for row in league["matches"]
                   if row["seed"] in seeds]
    for name in ("patrol-raids.json", "holdout.json"):
        data = json.loads((DOCS / "score-iteration" / name).read_bytes())
        for rivals in data.values():
            for rival in ("spar_raid", "spar_raid_early", "spar_attack_v2"):
                if rival in rivals:
                    for row in rivals[rival]["matches"][::2]:
                        all_results.append((row["seed"], Path(row["replay"]).name))
    return sorted(set(all_results))


def train(rows):
    bins = defaultdict(lambda: [0] * (HORIZON + 1))
    totals = defaultdict(lambda: [0] * (HORIZON + 1))
    for _, key, lifetime in rows:
        bins[key][lifetime] += 1
        totals[key[-1]][lifetime] += 1
    table = {}
    for length in range(4):
        for invaded in range(4):
            for close in range(2):
                key = length, invaded, close
                cells, global_cells = bins[key], totals[close]
                table[key] = [
                    (sum(cells[h:]) + 40 * sum(global_cells[h:]) / sum(global_cells))
                    / (sum(cells) + 40) for h in range(1, HORIZON + 1)
                ]
    return table


def main():
    files = source_replays()
    rows = []
    for seed, replay in files:
        rows.extend((seed, key, lifetime) for key, lifetime in observations(ROOT / "record" / replay))
    seeds = sorted({seed for seed, _, _ in rows})
    folds = {seed: i % 5 for i, seed in enumerate(seeds)}
    score = baseline_score = 0.0
    for fold in range(5):
        fit = [row for row in rows if folds[row[0]] != fold]
        table = train(fit)
        baseline = [
            sum(lifetime >= horizon for _, _, lifetime in fit) / len(fit)
            for horizon in range(1, HORIZON + 1)
        ]
        for seed, key, lifetime in rows:
            if folds[seed] == fold:
                for horizon, (prediction, prior) in enumerate(zip(table[key], baseline), 1):
                    score += (prediction - (lifetime >= horizon)) ** 2
                    baseline_score += (prior - (lifetime >= horizon)) ** 2
    table = train(rows)
    groups = [", ".join(f"{value:.5f}" for value in table[key]) for key in sorted(table)]
    body = "\n".join(f"    {{{group}}}," for group in groups)
    (BOT / "intercept_weights.hpp").write_text(
        "// Generated by train_intercept.py.\n#pragma once\n\n"
        "namespace b3_intercept {\n"
        f"inline constexpr double survives[32][{HORIZON}] = {{\n{body}\n}};\n"
        "}  // namespace b3_intercept\n", encoding="ascii")
    report = {
        "maps": len(seeds), "matches": len(files), "observations": len(rows),
        "folds": 5, "model_brier": score / (len(rows) * HORIZON),
        "horizon_prior_brier": baseline_score / (len(rows) * HORIZON),
    }
    (BOT / "intercept_training.json").write_text(json.dumps(report, indent=2) + "\n", encoding="ascii")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
