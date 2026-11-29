"""Score the fixed, fresh full-game pool from verified replay frames."""
import gzip
import hashlib
import itertools
import json
import random
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
KIT = HERE.parents[3]
sys.path.insert(0, str(HERE.parents[1] / "tools"))
from report_league import load_rows

NAMES = ["route_hand", "route_linear", "route_mlp", "route_tactical", "team097_v1.5"]
POOL, COUNT = 7319021, 12


def main():
    seeds = random.Random(POOL).sample(range(10000, 2**30), COUNT)
    with gzip.open(HERE / "dataset.jsonl.gz", "rt") as stream:
        assert not set(seeds).intersection(json.loads(line)["seed"] for line in stream)
    run = KIT / "build" / f"league-{POOL}-{COUNT}"
    hashes = {n: hashlib.sha256((KIT/"bots"/n/"strategy.hpp").read_bytes()).hexdigest() for n in NAMES}
    for n, digest in hashes.items():
        assert digest == (run / (n + ".sha256")).read_text().strip()
    rows = load_rows(run/"results", seeds, list(itertools.combinations(NAMES, 2)), False)
    summary = {n: Counter() for n in NAMES}
    head_to_head = {}
    for row in rows:
        pair = row["players"]
        key = " / ".join(pair)
        direct = head_to_head.setdefault(key, [0, 0])
        full = json.loads((KIT/"record"/row["replay"]).read_bytes())
        assert full["seed"] == row["seed"] and full["players"] == pair and full["result"] == row["result"]
        for game, brief in zip(full["games"], row["games"]):
            assert game["result"] == brief["result"] and game["seats"] == brief["seats"]
            frames, r = game["frames"], game["result"]
            assert r["status"] == "normal" and [f["turn"] for f in frames] == list(range(601))
            assert frames[-1]["score"] == r["score"]
            for seat, player in enumerate(game["seats"]):
                name, other = pair[player], 1-seat
                m = summary[name]
                won = r["winner"] == seat
                direct[player] += won
                m["games"] += 1
                m["wins"] += won
                m["errors"] += r["errors"][seat]
                ahead = frames[500]["score"][seat] > frames[500]["score"][other]
                m["ahead_at_500"] += ahead
                m["wins_from_ahead"] += ahead and won
                entry = None
                for previous, current in zip(frames, frames[1:]):
                    beam = current["beams"][seat]
                    outside = beam["alive"] and current["owner"][beam["y"]][beam["x"]] != str(seat)
                    if outside and entry is None:
                        entry = previous["score"][seat] - previous["score"][other]
                        m["excursions"] += 1
                    if entry is not None and (not outside or current["turn"] == 600):
                        m["excursion_margin"] += current["score"][seat] - current["score"][other] - entry
                        entry = None
                    m["cuts_suffered"] += sum(e["kind"] == "scrap" and e["seat"] == seat and
                        e["cause"] in ("cut", "restart_cut") for e in current["events"])
    out = dict(pool_seed=POOL, seeds=seeds, hashes=hashes, summary=summary, head_to_head=head_to_head, matches=rows)
    (HERE/"matches.json").write_text(json.dumps(out, separators=(",", ":"))+"\n", encoding="utf8")
    print(json.dumps({"summary":summary, "pairs":head_to_head}))


if __name__ == "__main__":
    main()
