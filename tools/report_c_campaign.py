"""Audit paired sparring results or a complete random-seed acceptance league."""
import argparse
import hashlib
import json
import random
from pathlib import Path

from report_league import KIT, label, load_rows, require, validate_game, validate_replay
from report_v3_matches import counts, summarize
from engine.match import summarize as judge
from engine.runtime import league_directory


OPPONENTS = ("team097_v1.5", "team097_v3", "team097_b2")
SPARRING = KIT / "build" / "platform-prelim" / "sparring" / "results"


def build_fingerprint(name):
    source = KIT / "bots" / name
    files = [p for p in source.iterdir() if p.suffix in (".cpp", ".hpp", ".h")
             or p.name == "CMakeLists.txt"]
    files.extend(KIT / "engine" / f for f in ("CMakeLists.txt", "runner.cpp", "bot_sdk.hpp"))
    digest = hashlib.sha256()
    for path in sorted(files):
        digest.update(path.name.encode() + b"\0" + path.read_bytes())
    return digest.hexdigest()[:16]


def development(player, fingerprints):
    rows = []
    seen = set()
    for opponent in OPPONENTS:
        directory = SPARRING / (fingerprints[player] + "-" + fingerprints[opponent])
        for path in sorted(directory.glob(f"{player}_{opponent}_*.json")):
            row = json.loads(path.read_bytes())
            key = (row["seed"], opponent)
            require(key not in seen and row["players"] == [player, opponent] and
                    path.name == f"{player}_{opponent}_{row['seed']}.json", str(path))
            seen.add(key)
            require([g["seats"] for g in row["games"]] == [[0, 1], [1, 0]], str(path))
            for game in row["games"]:
                validate_game(game)
            require(judge(row["games"]) == row["result"], str(path))
            require(Path(row["replay"]).name == row["replay"], str(path))
            validate_replay(KIT / "record" / row["replay"], row)
            rows.append(row)
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("players", nargs="+")
    parser.add_argument("--pool-seed", type=int, help="audit a complete independent league")
    parser.add_argument("--count", type=int, default=50)
    parser.add_argument("--output-dir", required=True, type=Path)
    args = parser.parse_args()
    names = [*args.players, *OPPONENTS]
    require(len(set(names)) == len(names) and all(Path(n).name == n for n in names),
            "expected distinct bot directory names")
    hashes = {n: hashlib.sha256((KIT / "bots" / n / "strategy.hpp").read_bytes()).hexdigest()
              for n in names}
    fingerprints = {n: build_fingerprint(n) for n in names}
    independent = args.pool_seed is not None
    if independent:
        require(len(args.players) == 1, "acceptance league must have one frozen finalist")
        run = league_directory(args.pool_seed, args.count)
        for n in names:
            require((run / f"{n}.sha256").read_text().strip() == hashes[n], f"{n} changed")
        seeds = random.Random(args.pool_seed).sample(range(10000, 2**30), args.count)
        used = {json.loads(p.read_bytes())["seed"] for p in SPARRING.glob("*/team097_c*_*.json")}
        require(used.isdisjoint(seeds), "league and development seeds overlap")
        rows = load_rows(run / "results", seeds, [(args.players[0], n) for n in OPPONENTS], True)
    else:
        rows = [row for n in args.players for row in development(n, fingerprints)]
        require(rows, "no sparring results match the current compiled-source fingerprints")
    stage = "独立验收" if independent else "开发筛选"
    lines = [f"# 策略{stage}", "", "每场使用同一张地图交换出生点打两局。胜率以裁判整场获胜数除以该组已完成场数。", "",
             "|策略|对手|整场胜/总场|胜率|单局比分胜/负/平|整场耗时决胜 胜/负|请求错误 己/对|",
             "|---|---|---:|---:|---:|---:|---:|"]
    stats = {}
    for player in args.players:
        stats[player] = {}
        for opponent in OPPONENTS:
            pair = [r for r in rows if r["players"] == [player, opponent]]
            summary = summarize(pair)
            wins = summary["matches"]["wins"]
            size = len(pair)
            rate = f"{wins / size:.1%}" if size else "待测"
            stats[player][opponent] = dict(matches_played=size, **summary)
            lines.append(f"|{label(player)}|{label(opponent)}|{wins}/{size}|{rate}|"
                         f"{counts(summary['score_games'], ('wins','losses','ties'))}|"
                         f"{counts(summary['timed_matches'], ('wins','losses'))}|"
                         f"{'/'.join(map(str, summary['errors']))}|")
    if independent:
        passed = all(v["matches"]["wins"] * 5 > v["matches_played"] * 4
                     for v in stats[args.players[0]].values())
        lines.extend(["", f"随机池编号为 `{args.pool_seed}`。三组胜率各自超过 80% 的验收结果为"
                      + ("通过。" if passed else "未达到。")])
    else:
        lines.extend(["", "开发地图按风格抽样，候选可能覆盖不同数量的种子。请按逐场明细核对共同地图。"])
    lines.extend(["", "[逐场比分、判定、种子、回放名与源码指纹](results.json)", ""])
    data = dict(stage=stage, pool_seed=args.pool_seed, strategy_sha256=hashes,
                current_build_fingerprints=fingerprints, statistics=stats, matches=rows)
    args.output_dir.mkdir(parents=True, exist_ok=True)
    (args.output_dir / "results.json").write_text(
        json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
    (args.output_dir / "README.md").write_text("\n".join(lines), encoding="utf-8")


if __name__ == "__main__":
    main()
