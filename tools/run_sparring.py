"""Run a seat-swapped, serial benchmark against the four style opponents."""
import argparse
import hashlib
import random
import sys
from pathlib import Path

from run_league import ROOT, build_bot, generate_map, refresh_index, run_pair


OPPONENTS = ("spar_large", "spar_small", "spar_attack_v2", "spar_raid_early")
STYLES = ("blocks", "lanes", "walls", "open", "mixed")


def map_pool(repeats):
    rng = random.Random(907162)
    maps = {style: [] for style in STYLES}
    for seed in rng.sample(range(100, 1000000), 1000):
        style = generate_map(seed)["style"]
        if len(maps[style]) < repeats:
            maps[style].append(seed)
        if all(len(seeds) == repeats for seeds in maps.values()):
            return [maps[style][i] for i in range(repeats) for style in STYLES]
    raise ValueError("could not fill all five map styles")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("players", nargs="+", help="directories under bots/")
    parser.add_argument("--opponents", nargs="+", default=OPPONENTS)
    parser.add_argument("--skip-per-style", type=int, default=0, choices=range(20))
    parser.add_argument("--maps-per-style", type=int, default=1, choices=range(1, 21))
    args = parser.parse_args()
    if set(args.players) & set(args.opponents):
        parser.error("player and opponent lists must be disjoint")
    seeds = map_pool(args.maps_per_style + args.skip_per_style)[len(STYLES) * args.skip_per_style:]
    work = ROOT / "build" / "platform-prelim" / "sparring"
    binaries, hashes = {}, {}
    for name in dict.fromkeys([*args.players, *args.opponents]):
        if Path(name).name != name or not (ROOT / "bots" / name / "strategy.hpp").is_file():
            parser.error("unknown bot directory: " + name)
        source = ROOT / "bots" / name
        digest = hashlib.sha256()
        for path in sorted([p for p in source.iterdir() if p.suffix in (".cpp", ".hpp", ".h")
                             or p.name == "CMakeLists.txt"] +
                            [ROOT / "engine" / f for f in ("CMakeLists.txt", "runner.cpp", "bot_sdk.hpp")]):
            digest.update(path.name.encode() + b"\0" + path.read_bytes())
        hashes[name] = digest.hexdigest()[:16]
        target = work / "bin" / (name + "-" + hashes[name])
        exe = target / "bin" / ("bot.exe" if sys.platform == "win32" else "bot")
        if not exe.is_file():
            print("Building", name, flush=True)
            exe, error = build_bot(source, target)
            if error:
                raise RuntimeError(error)
        binaries[name] = exe
    total = len(seeds) * len(args.players) * len(args.opponents)
    counter = 0
    try:
        for seed in seeds:
            for rival in args.opponents:
                for player in args.players:
                    names = (player, rival)
                    out = work / "results" / (hashes[player] + "-" + hashes[rival])
                    out.mkdir(parents=True, exist_ok=True)
                    result = run_pair((seed, names, [binaries[n] for n in names], out))
                    counter += 1
                    print(f"{counter}/{total} {seed} {player} / {rival}: {result['result']['wins']}", flush=True)
    finally:
        refresh_index(ROOT / "record")


if __name__ == "__main__":
    main()
