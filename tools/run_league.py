from __future__ import annotations

import argparse
import asyncio
import hashlib
import itertools
import json
import os
import random
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor
from datetime import datetime, timezone
from pathlib import Path

# This repository is installed as bots/team097 under the local player-kit.
ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
from engine.board import generate_map
from engine.game import MAX_TURNS
from engine.match import play_game, summarize
from engine.replay_index import refresh_index
from engine.runtime import build_bot, league_directory


def save(path, data):
    tmp = path.with_suffix(".tmp")
    with tmp.open("w", encoding="utf-8") as stream:
        stream.write(json.dumps(data, separators=(",", ":")))
        stream.flush()
        os.fsync(stream.fileno())
    tmp.replace(path)


def run_pair(job):
    seed, names, binaries, output = job
    key = f"{names[0]}_{names[1]}_{seed}"
    row = output / (key + ".json")
    if row.exists():
        return json.loads(row.read_text())
    board = generate_map(seed)
    dirs = [ROOT / "bots" / n for n in names]
    builds = {d: (p, None) for d, p in zip(dirs, binaries)}
    async def play():
        return [await play_game(board, seats, dirs, builds) for seats in ([0, 1], [1, 0])]
    games = asyncio.run(play())
    match = summarize(games)
    now = datetime.now(timezone.utc)
    filename = f"{now:%Y%m%dT%H%M%SZ}_league_{key}.json"
    save(ROOT / "record" / filename, dict(format="beam-match-v1", created_at=now.isoformat(),
         seed=seed, max_turns=MAX_TURNS, players=names, map=board, games=games,
         build_errors=[None, None], result=match))
    details = []
    for g in games:
        details.append(dict(seats=g["seats"], turns=g["frames"][-1]["turn"],
                            result=g["result"]))
    result = dict(seed=seed, players=names, games=details, result=match, replay=filename)
    save(row, result)
    return result


def main():
    parser = argparse.ArgumentParser(description="Two-leg round robin on a shared random map pool")
    parser.add_argument("names", nargs="+")
    parser.add_argument("--only-new", nargs="+", default=[])
    parser.add_argument("--seed", type=int, default=20261129)
    parser.add_argument("--count", type=int, default=48)
    parser.add_argument("--workers", type=int, default=1)
    options = parser.parse_args()
    if len(options.names) != len(set(options.names)) or any(Path(n).name != n for n in options.names):
        parser.error("Specify distinct local bot directory names")
    seeds = random.Random(options.seed).sample(range(10000, 2**30), options.count)
    run_dir = league_directory(options.seed, options.count)
    output = run_dir / "results"
    output.mkdir(parents=True, exist_ok=True)
    builds = {}
    for name in options.names:
        source = ROOT / "bots" / name
        digest = hashlib.sha256((source / "strategy.hpp").read_bytes()).hexdigest()
        build_dir = run_dir / (name + "-" + digest[:12])
        lock = run_dir / (name + ".sha256")
        if lock.exists() and lock.read_text() != digest:
            raise RuntimeError(f"{name} changed during the league; use a new pool")
        lock.write_text(digest)
        exe = build_dir / "bin" / ("bot.exe" if sys.platform == "win32" else "bot")
        if not exe.is_file():
            with tempfile.TemporaryDirectory(dir=run_dir) as temp:
                compiled, error = build_bot(source, Path(temp) / "build")
                if error:
                    raise RuntimeError(error)
                exe.parent.mkdir(parents=True, exist_ok=True)
                compiled.replace(exe)
        builds[name] = exe
    pairs = [p for p in itertools.combinations(options.names, 2)
             if not options.only_new or set(p).intersection(options.only_new)]
    jobs = [(s, p, [builds[n] for n in p], output) for s in seeds for p in pairs]
    if not jobs:
        parser.error("No eligible pair")
    with ProcessPoolExecutor(options.workers) as pool:
        for i, result in enumerate(pool.map(run_pair, jobs), 1):
            if i % 24 == 0 or i == len(jobs):
                print(f"{i}/{len(jobs)} matches completed", flush=True)
    refresh_index(ROOT / "record")


if __name__ == "__main__":
    main()
