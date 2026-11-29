"""Fit discounted, footprint-local face advantage from archived real closures."""
import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import re


HERE = Path(__file__).resolve().parent
HORIZON = 64
TARGETS = {"team097_b2", "team097_v3"}
WIDTH = 10


def choose_records(root):
    pools = defaultdict(list)
    for p in root.glob("*_league_*.json"):
        before, names = p.stem.split("_league_", 1)
        if before > "20261129T120000Z":
            continue
        match = re.fullmatch(r"(team097_[^_]+)_(team097_[^_]+)_(\d+)", names)
        if not match:
            continue
        a, b, seed = match.groups()
        target_count = len({a, b} & TARGETS)
        # All development maps are below one million. The date also freezes
        # this corpus before the first c-series acceptance or sparring match.
        if target_count and int(seed) >= 1000000:
            pools[int(seed)].append((-target_count, p.name, p))
    return [min(records)[2] for _, records in sorted(pools.items())]


def samples(record):
    board = record["map"]
    size = board["size"]
    terrain = "".join(board["terrain"])
    boost = {tuple(cell) for z in board["boost_zones"] for cell in z["cells"]}
    for game in record["games"]:
        if game["result"]["status"] != "normal":
            continue
        frames = game["frames"]
        for t in range(1, len(frames) - HORIZON):
            closed = [e["seat"] for e in frames[t]["events"] if e["kind"] == "capture"]
            if len(closed) != 1:
                continue
            seat = closed[0]
            if record["players"][game["seats"][seat]] not in TARGETS:
                continue
            before, after, future = ("".join(frames[i]["owner"])
                                     for i in (t - 1, t, t + HORIZON))
            own, rival = str(seat), str(1 - seat)
            home, away = board["calib"][seat], board["calib"][1 - seat]
            feat = [0.] * WIDTH
            target = immediate = 0
            for k, (old, new) in enumerate(zip(before, after)):
                if old == new or new != own:
                    continue
                x, y = k % size, k // size
                face = 3 if terrain[k] == "*" else 1
                d_home = abs(x - home[0]) + abs(y - home[1])
                d_away = abs(x - away[0]) + abs(y - away[1])
                # Sum these cell descriptors to describe exactly the footprint.
                offset = 5 * (old == rival)
                feat[offset] += face
                feat[offset + 1] += face * (d_away - d_home) / size
                feat[offset + 2] += face * max(0, 1 - d_away / 14)
                feat[offset + 3] += face * ((x, y) in boost)
                feat[offset + 4] += face * min(x, y, size - 1 - x, size - 1 - y) / size
                target += face * ((future[k] == own) - (future[k] == rival) + (old == rival))
                immediate += face * (1 + (old == rival))
            if immediate:
                yield feat, target, immediate


def solve(rows):
    # Weighted excursion ridge, with fixed shrinkage and no intercept (empty
    # captures have zero impact). Keep this dependency-free for the player kit.
    matrix = [[float(i == j) * 16 for j in range(WIDTH)] + [0.] for i in range(WIDTH)]
    for features, target, immediate in rows:
        for i, a in enumerate(features):
            scale = a / max(10, immediate)
            for j, b in enumerate(features):
                matrix[i][j] += scale * b
            matrix[i][-1] += scale * target
    for i in range(WIDTH):
        p = max(range(i, WIDTH), key=lambda j: abs(matrix[j][i]))
        matrix[i], matrix[p] = matrix[p], matrix[i]
        row = [x / matrix[i][i] for x in matrix[i]]
        matrix[i] = row
        for j in range(WIDTH):
            if j != i:
                a = matrix[j][i]
                matrix[j] = [v - a * w for v, w in zip(matrix[j], row)]
    return [row[-1] for row in matrix]


def metrics(rows, weights):
    error = [sum(a * b for a, b in zip(feat, weights)) - y for feat, y, _ in rows]
    return {"mae": sum(abs(e) for e in error) / len(error),
            "rmse": math.sqrt(sum(e * e for e in error) / len(error))}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--records", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, default=HERE)
    args = parser.parse_args()
    groups = {"train": [], "holdout": []}
    manifest = {}
    for path in choose_records(args.records):
        rec = json.loads(path.read_bytes())
        seed = rec["seed"]
        bucket = int(hashlib.sha256(str(seed).encode()).hexdigest()[:8], 16) % 5
        split = "holdout" if bucket == 0 else "train"
        rows = list(samples(rec))
        groups[split].extend(rows)
        manifest[path.name] = [seed, split, len(rows)]
    coefficients = solve(groups["train"])
    baseline = [1., 0., 0., 0., 0., 2., 0., 0., 0., 0.]
    scaled = sum(y * v for _, y, v in groups["train"]) / sum(v * v for _, _, v in groups["train"])
    stats = {g: {"samples": len(rows), "model": metrics(rows, coefficients),
                 "immediate": metrics(rows, baseline),
                 "discounted": metrics(rows, [v * scaled for v in baseline])}
             for g, rows in groups.items()}
    report = {"horizon": HORIZON, "coefficients": coefficients, "metrics": stats,
              "immediate_discount": scaled, "records": manifest}
    (args.output_dir / "training.json").write_text(json.dumps(report, indent=2) + "\n",
                                                   encoding="utf-8")
    lines = [", ".join(f"{x:.12g}" for x in coefficients[i:i+5]) for i in (0, 5)]
    header = ("#pragma once\nnamespace retention {\n"
              "inline constexpr double weights[2][5] = {\n"
              + "".join("    {" + line + "},\n" for line in lines) + "};\n}\n")
    (args.output_dir / "retention.hpp").write_text(header, encoding="utf-8")
    print(json.dumps(stats))


if __name__ == "__main__":
    main()
