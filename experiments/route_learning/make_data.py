"""Generate grouped route outcomes by branching the frozen league replays."""

from __future__ import annotations

import argparse
import gzip
import hashlib
import json
import math
import os
import random
import subprocess
import sys
from collections import deque
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
KIT = HERE.parents[3]
sys.path.insert(0, str(KIT))

from engine.board import CELLS, DELTAS, NEIGHBORS, SIZE, index
from engine.game import Beam, Game, MARK, MAX_TURNS, OPPOSITE
from engine.runtime import init_packet, turn_packet

WALL = ord("#")
KEY = ord("*")
MODES = ("expander", "interceptor")
TARGET_RESTART = 6
FRAMES_PER_SEED = 18


def restore(game, frame):
    game.owner = bytearray("".join(frame["owner"]), "ascii")
    game.contour = bytearray("".join(frame["contour"]), "ascii")
    game.beams = [Beam(b["seat"], b["x"], b["y"], b["dir"], b["restart_in"])
                  for b in frame["beams"]]
    game.turn = frame["turn"]
    game.score = frame["score"].copy()
    game.lead_turns = frame["lead_turns"].copy()
    return game


def legal_paths(game, seat):
    b = game.beams[seat]
    if not b.alive:
        return []
    paths = []
    for d, (dx, dy) in DELTAS.items():
        if d == OPPOSITE[b.dir]:
            continue
        touched = []
        for step in range(1, game.speed(b) + 1):
            x, y = b.x + step * dx, b.y + step * dy
            if not (0 <= x < SIZE and 0 <= y < SIZE):
                break
            c = index(x, y)
            if game.terrain[c] == WALL or game.contour[c] == MARK[seat]:
                break
            touched.append(c)
        if len(touched) == game.speed(b):
            paths.append((d, touched))
    return paths


def manhattan(a, b):
    return abs(a % SIZE - b % SIZE) + abs(a // SIZE - b // SIZE)


class ReactivePlayer:
    """Small state-reactive policies used only to produce short rollouts."""

    def __init__(self, seat, mode):
        self.seat = seat
        self.mode = mode
        self.owner = None
        self.home = None

    def home_distances(self, game):
        if self.owner != game.owner:
            self.owner = game.owner.copy()
            own = MARK[self.seat]
            todo = deque(cell for cell in CELLS if game.owner[cell] == own)
            self.home = [99] * len(game.owner)
            for cell in todo:
                self.home[cell] = 0
            while todo:
                cell = todo.popleft()
                for step in NEIGHBORS[cell]:
                    if self.home[step] == 99 and game.terrain[step] != WALL:
                        self.home[step] = self.home[cell] + 1
                        todo.append(step)
        return self.home

    def choose(self, game):
        seat = self.seat
        own, enemy = MARK[seat], MARK[1 - seat]
        beam, foe = game.beams[seat], game.beams[1 - seat]
        choices = legal_paths(game, seat)
        if not choices:
            return beam.dir
        trail = game.contour.count(own)
        home = self.home_distances(game)
        close_foe = foe.alive and manhattan(beam.cell, foe.cell) <= 14
        foe_cells = [c for c in CELLS if game.contour[c] == enemy] if (
            self.mode == "interceptor" and game.contour.count(enemy)
        ) else []
        foe_paths = legal_paths(game, 1 - seat) if close_foe else []
        min_trail = 3 if self.mode == "interceptor" else 7

        def value(choice):
            direction, touched = choice
            cell = touched[-1]
            # Sweep and collision resolve on the actual board in Game.advance.
            attacks = game.contour.count(enemy) > 0 and any(
                game.contour[c] == enemy for c in touched
            )
            closes = trail and any(game.owner[c] == own for c in touched)
            potential = sum((3 if game.terrain[c] == KEY else 1) + (game.owner[c] == enemy)
                            for c in touched if game.owner[c] != own)
            score = potential + 0.2 * (direction == beam.dir)
            if closes:
                score += 11 if trail >= min_trail or close_foe else -5
            elif trail >= min_trail or (trail and close_foe):
                score -= (3.5 if close_foe else 2.5) * home[cell]
            else:
                score -= 0.7 * home[cell]
            if close_foe and game.owner[cell] != own:
                score += 0.4 * min(manhattan(cell, foe.cell), 8)
            if foe_cells and trail < min_trail:
                score -= 1.1 * min(manhattan(cell, target) for target in foe_cells)
            score += attacks * (24 if self.mode == "interceptor" else 12)
            for _, opposing in foe_paths:
                previous, foe_previous = beam.cell, foe.cell
                for a, b in zip(touched, opposing):
                    if (a == b or (a == foe_previous and b == previous)) and game.owner[a] != own:
                        score -= 25
                        break
                    previous, foe_previous = a, b
            return score

        return max(choices, key=value)[0]


def margin(game, seat):
    return game.score[seat] - game.score[1 - seat]


def rollout(board, frame, seat, route, horizon, mode):
    game = restore(Game(board), frame)
    start_margin = margin(game, seat)
    our_policy = ReactivePlayer(seat, "expander")
    opponent = ReactivePlayer(1 - seat, mode)
    scrap = [0, 0]
    cut = [0, 0]
    route_active = True
    for turn in range(horizon):
        commands = ["", ""]
        commands[seat] = route[turn] if route_active and turn < len(route) else our_policy.choose(game)
        commands[1 - seat] = opponent.choose(game)
        for event in game.advance(commands):
            if event["kind"] == "scrap":
                hit = event["seat"]
                scrap[hit] += 1
                cut[hit] += event["cause"] in ("cut", "restart_cut")
                route_active = route_active and hit != seat
    gain = margin(game, seat) - start_margin
    score_adjustment = TARGET_RESTART * (scrap[1 - seat] - scrap[seat])
    if game.turn == MAX_TURNS:
        score_adjustment = 25 * ((margin(game, seat) > 0) - (margin(game, seat) < 0))
    return {"mode": mode, "margin_delta": gain, "scraps": [scrap[seat], scrap[1 - seat]],
            "cuts": [cut[seat], cut[1 - seat]], "target": gain + score_adjustment}


def window(turn):
    return 0 if turn < 100 else 1 if turn < 280 else 2 if turn < 500 else 3


def sample_frames(replay, rng, count):
    # Keep the source observations distributed across turns, seats, and threat levels.
    pools = {}
    for g, game in enumerate(replay["games"]):
        if game["result"]["status"] != "normal":
            continue
        for frame in game["frames"][:-1:3]:
            for seat in (0, 1):
                own, foe = frame["beams"][seat], frame["beams"][1 - seat]
                if not own["alive"]:
                    continue
                gap = frame["score"][seat] - frame["score"][1 - seat]
                has_trail = any(str(seat) in row for row in frame["contour"])
                near = foe["alive"] and abs(own["x"] - foe["x"]) + abs(own["y"] - foe["y"]) <= 12
                key = (window(frame["turn"]), g, seat, has_trail, near, (gap > 0) - (gap < 0))
                pools.setdefault(key, []).append((g, seat, frame))
    keys = sorted(pools)
    rng.shuffle(keys)
    for pool in pools.values():
        rng.shuffle(pool)
    sampled = []
    for _ in range(3):
        for key in keys:
            if pools[key]:
                sampled.append(pools[key].pop())
                if len(sampled) == count:
                    return sampled
    return sampled


def probe_routes(exe, board, samples):
    payload = []
    for _, seat, frame in samples:
        payload.extend((init_packet(board, seat), turn_packet(frame)))
    result = subprocess.run([exe], input=b"".join(payload), capture_output=True, timeout=120, check=True)
    lines = result.stdout.splitlines()
    if len(lines) != len(payload):
        raise RuntimeError(f"Probe returned {len(lines)} lines for {len(payload)} requests")
    result = [json.loads(line) for line in lines]
    if any(entry != [] for entry in result[::2]):
        raise ValueError("Expected an empty initialization response from the route probe")
    return result[1::2]


def generate_seed(job):
    seed, split, rows, exe, count = job
    rng = random.Random(seed ^ 291361)
    # One match from each of three pairings gives multiple playing styles per map.
    groups = []
    for source in rng.sample(rows, 3):
        replay = json.loads((KIT / "record" / source["replay"]).read_bytes())
        samples = sample_frames(replay, rng, count // 3 * 2)
        predictions = probe_routes(exe, replay["map"], samples)
        accepted = 0
        for ((game_id, seat, frame), routes) in zip(samples, predictions):
            if len(routes) < 2:
                continue
            route_limit = MAX_TURNS - frame["turn"]
            actions = [c["actions"] for c in routes]
            if len(set(actions)) != len(actions) or any(
                not a or len(a) > route_limit or set(a) - DELTAS.keys() for a in actions
            ):
                raise ValueError("Probe returned an invalid route")
            horizon = min(route_limit, max(8, max(map(len, actions)) + 4))
            candidates = []
            for candidate in routes:
                if len(candidate["features"]) != 24 or not all(map(math.isfinite, candidate["features"])):
                    raise ValueError("Probe returned invalid features")
                outcomes = [rollout(replay["map"], frame, seat, candidate["actions"], horizon, mode)
                            for mode in MODES]
                candidates.append(dict(candidate, outcomes=outcomes,
                                       target=sum(r["target"] for r in outcomes) / len(outcomes)))
            groups.append({"seed": seed, "split": split, "source": source["replay"],
                           "game": game_id, "seat": seat, "turn": frame["turn"] + 1,
                           "score_gap": frame["score"][seat] - frame["score"][1 - seat],
                           "horizon": horizon, "candidates": candidates})
            accepted += 1
            if accepted == count // 3:
                break
    return groups


def cached_seed(job):
    task, directory = job
    path = directory / (str(task[0]) + ".json")
    if path.exists():
        return json.loads(path.read_bytes())
    groups = generate_seed(task)
    if not groups:
        raise RuntimeError(f"No decisions for seed {task[0]}")
    tmp = path.with_suffix(".tmp")
    with tmp.open("wb") as stream:
        stream.write(json.dumps(groups, separators=(",", ":"), allow_nan=False).encode())
        stream.flush()
        os.fsync(stream.fileno())
    tmp.replace(path)
    return groups


def run():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", type=Path, default=KIT / "build" / "route_learning" /
                        ("route_probe.exe" if os.name == "nt" else "route_probe"))
    parser.add_argument("--out", type=Path, default=HERE / "dataset.jsonl.gz")
    parser.add_argument("--workers", type=int, default=1)
    parser.add_argument("--frames-per-seed", type=int, default=FRAMES_PER_SEED)
    args = parser.parse_args()
    if args.frames_per_seed < 3 or args.frames_per_seed % 3 or args.workers < 1:
        parser.error("frames per seed must be a positive multiple of 3 and workers must be positive")

    league = json.loads((HERE.parents[1] / "docs" / "league-results.json").read_bytes())
    seeds = random.Random(4511626).sample(league["seeds"], len(league["seeds"]))
    if len(seeds) != 48:
        raise ValueError("Expected the frozen 48-map league")
    jobs = []
    for i, seed in enumerate(seeds):
        rows = [r for r in league["matches"] if r["seed"] == seed and
                all(g["result"]["status"] == "normal" for g in r["games"])]
        split = "train" if i < 32 else "valid" if i < 40 else "test"
        jobs.append((seed, split, rows, str(args.probe.resolve()), args.frames_per_seed))

    key = hashlib.sha256(Path(__file__).read_bytes() + args.probe.read_bytes()
                         + str(args.frames_per_seed).encode() +
                         (HERE.parents[1] / "docs" / "league-results.json").read_bytes()).hexdigest()[:16]
    cache = KIT / "build" / "route_learning" / key
    cache.mkdir(parents=True, exist_ok=True)
    temp = args.out.with_suffix(".tmp")
    written = 0
    with ProcessPoolExecutor(args.workers) as pool, temp.open("wb") as raw:
        with gzip.GzipFile(fileobj=raw, filename="", mode="wb", mtime=0, compresslevel=6) as output:
            for i, groups in enumerate(pool.map(cached_seed, [(j, cache) for j in jobs]), 1):
                if not groups:
                    raise RuntimeError(f"No usable decisions from seed {jobs[i - 1][0]}")
                for group in groups:
                    output.write((json.dumps(group, separators=(",", ":"), allow_nan=False) + "\n")
                                 .encode("utf-8"))
                written += len(groups)
                if i % 8 == 0:
                    print(f"{i}/{len(jobs)} maps; {written} decision groups", flush=True)
        raw.flush()
        os.fsync(raw.fileno())
    temp.replace(args.out)


if __name__ == "__main__":
    run()
