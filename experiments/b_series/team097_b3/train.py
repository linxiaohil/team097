"""Train initial-board policy selection on archived local matches."""

import json
import math
import random
import sys
from collections import Counter, defaultdict
from pathlib import Path


BOT = Path(__file__).resolve().parent
ROOT = BOT.parents[1]
sys.path.insert(0, str(ROOT))
from engine.board import NEIGHBORS, generate_map

DOCS = ROOT / "bots/team097/docs"
ALIASES = {
    "team097_sweep": "team097_v2",
    "team097_patrol": "team097_v3",
}
STRATEGIES = ("team097_v2", "team097_v3")


def features(board, seat):
    size = board["size"]
    x, y = board["calib"][seat]
    ex, ey = board["calib"][1 - seat]
    terrain = "".join(board["terrain"])
    boosts = {tuple(cell) for zone in board["boost_zones"] for cell in zone["cells"]}
    total_wall = total_key = central_wall = forward_wall = near_wall = 0
    forward_key = near_key = near_boost = perimeter_wall = 0
    for r in range(size):
        for c in range(size):
            cell = terrain[r * size + c]
            is_wall = cell == "#"
            is_key = cell == "*"
            near = abs(c - x) + abs(r - y)
            total_wall += is_wall
            total_key += is_key
            if c in (0, size - 1) or r in (0, size - 1):
                perimeter_wall += is_wall
            if abs(c - size // 2) + abs(r - size // 2) <= 10:
                central_wall += is_wall
            if near <= 12:
                near_wall += is_wall
                near_key += is_key
                near_boost += (c, r) in boosts
                if (c - x) * (ex - x) + (r - y) * (ey - y) > 0:
                    forward_wall += is_wall
                    forward_key += is_key
    start = y * size + x
    goal = ey * size + ex
    distance = {start: 0}
    queue = [start]
    for cell in queue:
        if cell == goal:
            break
        for neighbor in NEIGHBORS[cell]:
            if neighbor not in distance and terrain[neighbor] != "#":
                distance[neighbor] = distance[cell] + 1
                queue.append(neighbor)
    direct = abs(x - ex) + abs(y - ey)
    return (
        total_wall, total_key, central_wall, perimeter_wall, near_wall, near_key,
        forward_wall, forward_key, near_boost, direct, distance.get(goal, size * size) - direct,
        min(x, size - 1 - x), min(y, size - 1 - y),
        (ey - y) * (1 if seat == 1 else -1),
    )


def archive_rows():
    latest = json.loads((DOCS / "v3-matches/results.json").read_bytes())
    for row in latest["matches"]:
        yield row["seed"], row["players"], [
            (game["seats"], game["result"]["score"]) for game in row["games"]
            if game["result"]["status"] == "normal"
        ]
    for path in sorted((DOCS / "score-iteration").glob("*.json")):
        data = json.loads(path.read_bytes())
        for player, opponents in data.items():
            for rival, series in opponents.items():
                names = [ALIASES.get(name, name) for name in (player, rival)]
                if not set(names).intersection(STRATEGIES):
                    continue
                for row in series["matches"]:
                    legs = []
                    for game in row["legs"]:
                        seat, margin = game["seat"], game["margin"]
                        if margin is not None:
                            legs.append(([0, 1] if seat == 0 else [1, 0],
                                         [margin, 0] if seat == 0 else [0, margin]))
                    yield row["seed"], names, legs


def load_samples():
    margins = defaultdict(dict)
    head_to_head = {}
    for seed, names, legs in archive_rows():
        for seats, scores in legs:
            for index, name in enumerate(names):
                if name not in STRATEGIES:
                    continue
                seat = seats.index(index)
                margin = scores[seat] - scores[1 - seat]
                rival = names[1 - index]
                if rival not in STRATEGIES:
                    margins[(seed, seat, rival)][name] = margin
                elif name == STRATEGIES[1]:
                    head_to_head[(seed, seat)] = -margin
    boards = {}
    samples = []
    for (seed, seat, rival), values in sorted(margins.items()):
        if len(values) != 2:
            continue
        if seed not in boards:
            boards[seed] = generate_map(seed)
        samples.append((seed, seat, rival, features(boards[seed], seat),
                        values[STRATEGIES[0]], values[STRATEGIES[1]]))
    for (seed, seat), difference in sorted(head_to_head.items()):
        if seed not in boards:
            boards[seed] = generate_map(seed)
        samples.append((seed, seat, "head_to_head", features(boards[seed], seat),
                        difference / 2, -difference / 2))
    return samples


def fit(samples, penalty):
    width = len(samples[0][3])
    cols = list(zip(*(sample[3] for sample in samples)))
    mean = [sum(col) / len(col) for col in cols]
    scale = [max(1.0, math.sqrt(sum((x - m) ** 2 for x in col) / len(col)))
             for col, m in zip(cols, mean)]
    data = [[1.0] + [(x - m) / s for x, m, s in zip(sample[3], mean, scale)]
            for sample in samples]
    weights = [1 / len(samples)] * len(samples)
    labels = [max(-300, min(300, sample[4] - sample[5])) for sample in samples]
    n = width + 1
    system = [[sum(row[i] * row[j] * w for row, w in zip(data, weights)) +
               (penalty if i == j and i else 0) for j in range(n)] +
              [sum(row[i] * y * w for row, y, w in zip(data, labels, weights))]
              for i in range(n)]
    for i in range(n):
        normalizer = system[i][i]
        system[i] = [x / normalizer for x in system[i]]
        for j in range(n):
            if j != i:
                factor = system[j][i]
                system[j] = [x - factor * y for x, y in zip(system[j], system[i])]
    coefficients = [row[-1] for row in system]
    linear = [c / s for c, s in zip(coefficients[1:], scale)]
    intercept = coefficients[0] - sum(c * x for c, x in zip(linear, mean))
    return intercept, linear


def predict(model, row):
    intercept, linear = model
    return intercept + sum(c * x for c, x in zip(linear, row))


def evaluate(samples, predictions, threshold):
    total = len(samples)
    chosen = [(s, s[4] if prediction > threshold else s[5])
              for s, prediction in zip(samples, predictions)]
    common = [(s, value) for s, value in chosen if s[2] != "head_to_head"]
    observed = [[value for _, value in common],
                [s[4] for s, _ in common],
                [s[5] for s, _ in common]]
    return {
        "selected_v2": sum(x > threshold for x in predictions),
        "choice_accuracy": sum(value >= max(s[4], s[5]) for s, value in chosen) / total,
        "mean_gain_vs_v3": sum(value - s[5] for s, value in chosen) / total,
        "common_opponent": {
            "games": len(common),
            "score_wins_b3_v2_v3": [sum(x > 0 for x in values) for values in observed],
            "mean_margin_b3_v2_v3": [sum(values) / len(values) for values in observed],
        },
    }


def main():
    samples = load_samples()
    maps = sorted({sample[0] for sample in samples})
    random.Random(973).shuffle(maps)
    fold_of = {seed: index % 5 for index, seed in enumerate(maps)}
    penalty = 2.0
    threshold = 6.0
    predictions = [None] * len(samples)
    for fold in range(5):
        model = fit([sample for sample in samples if fold_of[sample[0]] != fold], penalty)
        for index, sample in enumerate(samples):
            if fold_of[sample[0]] == fold:
                predictions[index] = predict(model, sample[3])
    report = {
        "maps": len(maps), "observations": len(samples),
        "opponents": Counter(sample[2] for sample in samples),
        "penalty": penalty, "threshold": threshold,
        "oof_metrics": evaluate(samples, predictions, threshold),
    }
    (BOT / "training.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
