"""Verify the b-series campaign and write its match and map summaries."""

import argparse
import hashlib
import json
import random
from itertools import product
from pathlib import Path

from report_league import KIT, REPO, label, load_rows, require, validate_game
from report_sparring import load_match
from report_v3_matches import summarize
from run_sparring import STYLES, generate_map, map_pool

from engine.runtime import league_directory


B2, B3 = "team097_b2", "team097_b3"
V15, V2, V3 = "team097_v1.5", "team097_v2", "team097_v3"
RAID, EARLY = "spar_raid", "spar_raid_early"
CANDIDATES = tuple(f"team097_b{i}" for i in range(1, 7))
COMMON = (V15, V2, RAID, EARLY)
FINAL_PAIRS = list(product((B2,), (*COMMON, V3))) + list(product((V3,), COMMON))
POOL_SEED, HOLDOUT_COUNT = 671324913, 20
B7 = "team097_b7"
RECHECK_SEED, RECHECK_COUNT = 208835316, 10
RECHECK_PAIRS = [(B7, B2)] + list(product((B7, B2), (*COMMON, V3)))
DISPLAY = {RAID: "持续抢地", EARLY: "开局抢地"}


def name(bot):
    return DISPLAY.get(bot, label(bot))


def sparring_hash(bot):
    source = KIT / "bots" / bot
    inputs = [p for p in source.iterdir()
              if p.suffix in (".cpp", ".hpp", ".h") or p.name == "CMakeLists.txt"]
    inputs.extend(KIT / "engine" / f for f in ("CMakeLists.txt", "runner.cpp", "bot_sdk.hpp"))
    digest = hashlib.sha256()
    for path in sorted(inputs):
        digest.update(path.name.encode() + b"\0" + path.read_bytes())
    return digest.hexdigest()[:16]


def load_sparring(seeds, pairs, hashes):
    results = KIT / "build" / "platform-prelim" / "sparring" / "results"
    rows = []
    for index, seed in enumerate(seeds):
        style = STYLES[index % len(STYLES)]
        for contender, rival in pairs:
            directory = results / f"{hashes[contender]}-{hashes[rival]}"
            games, _ = load_match([directory], seed, contender, rival, style)
            result = directory / f"{contender}_{rival}_{seed}.json"
            row = json.loads(result.read_bytes())
            for game in row["games"]:
                validate_game(game)
            require([
                len(game["frames"]) - 1 for game in games
            ] == [game["turns"] for game in row["games"]], f"turn count mismatch: {result.name}")
            rows.append(row)
    return rows


def annotate(rows, styles):
    for row in rows:
        row["style"] = styles[row["seed"]]
        row["normal_game_margin"] = []
        for game in row["games"]:
            result = game["result"]
            seat = game["seats"].index(0)
            scores = result["score"]
            margin = scores[seat] - scores[1 - seat]
            row["normal_game_margin"].append(margin if result["status"] == "normal" else None)
        margins = row["normal_game_margin"]
        row["normal_match_margin"] = sum(margins) if None not in margins else None
    return rows


def group(rows, pairs):
    return {
        contender: {
            rival: summarize([r for r in rows if r["players"] == [contender, rival]])
            for first, rival in pairs if first == contender
        }
        for contender in dict.fromkeys(pair[0] for pair in pairs)
    }


def compare_common(rows):
    lookup = {(r["seed"], *r["players"]): r for r in rows}
    seeds = sorted({r["seed"] for r in rows})
    paired = {}
    for rival in COMMON:
        counts = dict(b2_only=0, v3_only=0, both=0, neither=0)
        for seed in seeds:
            b2 = lookup[seed, B2, rival]["result"]["winner"] == 0
            v3 = lookup[seed, V3, rival]["result"]["winner"] == 0
            key = {(True, False): "b2_only", (False, True): "v3_only",
                   (True, True): "both", (False, False): "neither"}[b2, v3]
            counts[key] += 1
        paired[rival] = counts
    return paired


def format_results(stats):
    match_wins = stats["matches"].get("wins", 0)
    match_count = sum(stats["matches"].values())
    games = stats["score_games"]
    score = "/".join(str(games.get(k, 0)) for k in ("wins", "losses", "ties"))
    margin = stats["mean_leg_margin"]
    average = "—" if margin is None else f"{margin:+.2f}"
    times = stats["timed_matches"]
    clock = f'{times.get("wins", 0)}/{times.get("losses", 0)}'
    return f"{match_wins}/{match_count} | {score} | {average} | {clock}"


def render(data):
    phases = data["phases"]
    holdout = phases["holdout"]
    total = sum(len(phase["matches"]) for phase in phases.values())
    errors = sum(sum(game["result"]["errors"]) for phase in phases.values()
                 for row in phase["matches"] for game in row["games"])
    lines = [
        "# b 系列策略验证", "",
        "b2 在两批共 30 张新图上对两类抢地陪练各赢 25 场，适合用于这两类对局。五个对手等权时，整场胜率为 91/150（60.7%），距离 80% 仍有 19.3 个百分点。直接对 v3 为 7/30，保留 v3 为默认参赛版。",
        "",
        "共试验七个候选。b3 的最终模型用历史回放预测对手何时收线，按地图五折验证的 Brier 分数从 0.12973 降到 0.10484。它在两轮开发对战中赢 19/30 场，b2 赢 21/30 场。b3 权重冻结前的 15 场预跑另存备份，未计入以下统计。[七版源码、训练脚本和说明](../../experiments/b_series/)",
        "",
        f"共核验 {total} 场换位比赛、{2 * total} 局，请求错误合计 {errors} 次。初筛和复选各按五种地形取一图。"
        f"冻结 b2 后，使用种子池 `{POOL_SEED}` 独立抽取 {HOLDOUT_COUNT} 张图进行验收。",
        "",
        "## 开发筛选", "",
        "| 批次 | 策略 | 对手 | 整场胜/场数 | 终局比分胜/负/平 | 平均单局分差 | 耗时决胜胜/负 |",
        "| --- | --- | --- | ---: | ---: | ---: | ---: |",
    ]
    for phase, title in (("screening", "初筛"), ("selection", "复选")):
        for contender, opponents in phases[phase]["by_matchup"].items():
            for rival, stats in opponents.items():
                lines.append(f"| {title} | {name(contender)} | {name(rival)} | {format_results(stats)} |")
    lines.extend([
        "", "## 新图验收", "",
        "| 策略 | 对手 | 整场胜/场数 | 终局比分胜/负/平 | 平均单局分差 | 耗时决胜胜/负 |",
        "| --- | --- | ---: | ---: | ---: | ---: |",
    ])
    for contender, opponents in holdout["by_matchup"].items():
        for rival, stats in opponents.items():
            lines.append(f"| {name(contender)} | {name(rival)} | {format_results(stats)} |")
    stats = summarize([r for r in holdout["matches"] if r["players"][0] == B2])
    wins = stats["matches"].get("wins", 0)
    count = sum(stats["matches"].values())
    clock = stats["timed_matches"].get("wins", 0)
    lines.extend([
        "",
        f"b2 合计赢得 {wins}/{count} 场（{wins / count:.0%}），其中 {clock} 场由耗时决胜。",
        "", "### 同图共同对手", "",
        "| 对手 | b2 单独赢 | v3 单独赢 | 两版皆赢 | 两版皆未赢 |",
        "| --- | ---: | ---: | ---: | ---: |",
    ])
    for rival, stats in holdout["paired_common"].items():
        values = " | ".join(str(v) for v in stats.values())
        lines.append(f"| {name(rival)} | {values} |")
    lines.extend([
        "", "### 同图共同对手按地形", "",
        "| 地形 | 地图数 | b2 整场胜/场数 | v3 整场胜/场数 | b2 平均单局分差 | v3 平均单局分差 |",
        "| --- | ---: | ---: | ---: | ---: | ---: |",
    ])
    for style, stats in holdout["by_style"].items():
        b2, v3 = stats[B2], stats[V3]
        count = sum(b2["matches"].values())
        rows = [f'{side["matches"].get("wins", 0)}/{count}' for side in (b2, v3)]
        margins = [side["mean_leg_margin"] for side in (b2, v3)]
        averages = " | ".join("—" if n is None else f"{n:+.2f}" for n in margins)
        lines.append(f"| {style} | {count // len(COMMON)} | {' | '.join(rows)} | {averages} |")
    lines.extend([
        "", "## b7 和 b2 在另外十张随机地图上的对照", "",
        f"b7 从 b2 派生，针对出发和回程的风险估计不一致做了修改。两份源码均在使用种子池 `{RECHECK_SEED}` 前冻结。每个对手各十场，另测两版直接交手。",
        "", "| 策略 | 对手 | 整场胜/场数 | 终局比分胜/负/平 | 平均单局分差 | 耗时决胜胜/负 |",
        "| --- | --- | ---: | ---: | ---: | ---: |",
    ])
    for contender, opponents in phases["recheck"]["by_matchup"].items():
        for rival, stats in opponents.items():
            lines.append(f"| {name(contender)} | {name(rival)} | {format_results(stats)} |")
    lines.extend([
        "", "## b2 两批独立地图合计", "",
        "| 对手 | 整场胜/场数 | 终局比分胜/负/平 | 平均单局分差 | 耗时决胜胜/负 |",
        "| --- | ---: | ---: | ---: | ---: |",
    ])
    combined = [row for phase in (holdout, phases["recheck"]) for row in phase["matches"] if row["players"][0] == B2]
    for rival in (*COMMON, V3):
        lines.append(f"| {name(rival)} | {format_results(summarize([r for r in combined if r['players'][1] == rival]))} |")
    lines.append(f"| 合计 | {format_results(summarize(combined))} |")
    lines.extend([
        "", "比分统计只纳入正常结束的单局，整场胜负采用裁判判定。",
        "独立验收只涉及这些本地对手，含实时搜索预算的重跑可能因机器负载产生不同结果。",
        "", "[种子、座位、逐场比分与回放文件名](results.json)", "",
    ])
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", type=Path, default=REPO / "docs" / "b-series")
    args = parser.parse_args()
    try:
        old_maps = map_pool(8)
        screening, selection = old_maps[30:35], old_maps[35:40]
        holdout = random.Random(POOL_SEED).sample(range(10000, 2**30), HOLDOUT_COUNT)
        recheck = random.Random(RECHECK_SEED).sample(range(10000, 2**30), RECHECK_COUNT)
        all_seeds = screening + selection + holdout + recheck
        require(len(set(all_seeds)) == len(all_seeds), "map pools overlap")
        all_maps = {seed: generate_map(seed)["style"] for seed in all_seeds}
        all_bots = (*CANDIDATES, V15, V2, V3, RAID, EARLY)
        hashes = {bot: sparring_hash(bot) for bot in all_bots}
        run = league_directory(POOL_SEED, HOLDOUT_COUNT)
        snapshots = {}
        for bot in {bot for pair in FINAL_PAIRS for bot in pair}:
            expected = (run / f"{bot}.sha256").read_text().strip()
            source = KIT / "bots" / bot / "strategy.hpp"
            require(hashlib.sha256(source.read_bytes()).hexdigest() == expected,
                    f"league strategy snapshot differs: {bot}")
            snapshots[bot] = expected
        final = load_rows(run / "results", holdout, FINAL_PAIRS, verify_replays=True)
        batches = [
            ("screening", screening, list(product(CANDIDATES, (V2, V3, EARLY)))),
            ("selection", selection, list(product((B2, B3), (V2, V3, RAID)))),
            ("holdout", holdout, FINAL_PAIRS),
        ]
        phases = {}
        for batch, seeds, pairs in batches:
            rows = final if batch == "holdout" else load_sparring(seeds, pairs, hashes)
            phases[batch] = {
                "seeds": seeds, "matches": annotate(rows, all_maps), "by_matchup": group(rows, pairs),
            }
        next_run = league_directory(RECHECK_SEED, RECHECK_COUNT)
        for bot in {bot for pair in RECHECK_PAIRS for bot in pair}:
            expected = (next_run / f"{bot}.sha256").read_text().strip()
            require(hashlib.sha256((KIT / "bots" / bot / "strategy.hpp").read_bytes()).hexdigest() == expected,
                    f"recheck source differs: {bot}")
            snapshots[bot] = expected
        follow = load_rows(next_run / "results", recheck, RECHECK_PAIRS, verify_replays=True)
        phases["recheck"] = {
            "seeds": recheck, "matches": annotate(follow, all_maps), "by_matchup": group(follow, RECHECK_PAIRS),
        }
        replay_names = [row["replay"] for phase in phases.values() for row in phase["matches"]]
        require(len(replay_names) == len(set(replay_names)) == 410, "unexpected or duplicated replays")
        common = [row for row in final if row["players"][1] in COMMON]
        phases["holdout"]["paired_common"] = compare_common(common)
        phases["holdout"]["by_style"] = {
            style: {
                contender: summarize([row for row in common
                                      if row["style"] == style and row["players"][0] == contender])
                for contender in (B2, V3)
            }
            for style in STYLES if any(all_maps[seed] == style for seed in holdout)
        }
        data = {"pool_seed": POOL_SEED, "recheck_pool_seed": RECHECK_SEED, "sparring_hashes": hashes,
                "holdout_strategy_sha256": snapshots, "phases": phases}
        args.output_dir.mkdir(parents=True, exist_ok=True)
        (args.output_dir / "README.md").write_text(render(data), encoding="utf-8")
        (args.output_dir / "results.json").write_text(
            json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8"
        )
    except (KeyError, OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
