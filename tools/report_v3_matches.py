"""Verify and report the v3 head-to-head run on a common map pool."""

import argparse
import hashlib
import json
import random
from collections import Counter
from pathlib import Path

from report_league import KIT, REPO, label, load_rows, require
from engine.runtime import league_directory


CHALLENGER = "team097_v3"
OPPONENTS = ("team097_v1.0", "team097_v1.4", "team097_v1.5", "team097_v2")
PAIRS = [(CHALLENGER, opponent) for opponent in OPPONENTS]
REASON_KEYS = ("wins", "score", "lead_turns", "time_us", "forfeit", "double_loss", "adjudication")


def winner_label(winner, challenger, reason):
    if winner is None:
        return "double_loss" if reason == "double_loss" else "pending"
    return "wins" if winner == challenger else "losses"


def summarize(rows):
    matches, games, score_games = Counter(), Counter(), Counter()
    match_reasons, game_reasons = Counter(), Counter()
    timed_matches = Counter()
    official_pairs, score_pairs = Counter(), Counter()
    errors = [0, 0]
    margins = []
    for row in rows:
        match = row["result"]
        matches[winner_label(match["winner"], 0, match["reason"])] += 1
        match_reasons[match["reason"]] += 1
        if match["reason"] == "time_us":
            timed_matches[winner_label(match["winner"], 0, match["reason"])] += 1
        official_pairs[f"{match['wins'][0]}-{match['wins'][1]}"] += 1
        pair_scores = Counter()
        for game in row["games"]:
            leg = game["result"]
            seat = game["seats"].index(0)
            games[winner_label(leg["winner"], seat, leg["reason"])] += 1
            game_reasons[leg["reason"]] += 1
            errors[0] += leg["errors"][seat]
            errors[1] += leg["errors"][1 - seat]
            if leg["status"] == "normal":
                margin = leg["score"][seat] - leg["score"][1 - seat]
                margins.append(margin)
                pair_scores["wins" if margin > 0 else "losses" if margin < 0 else "ties"] += 1
            else:
                pair_scores["technical"] += 1
        score_games.update(pair_scores)
        if pair_scores["technical"]:
            score_pairs["technical"] += 1
        else:
            score_pairs[f"{pair_scores['wins']}-{pair_scores['losses']}"] += 1
    return {
        "matches": matches, "games": games, "score_games": score_games,
        "official_pairs": official_pairs, "score_pairs": score_pairs,
        "match_reasons": match_reasons, "game_reasons": game_reasons,
        "timed_matches": timed_matches,
        "mean_leg_margin": sum(margins) / len(margins) if margins else None,
        "errors": errors,
    }


def counts(values, keys):
    return "/".join(str(values.get(key, 0)) for key in keys)


def render(data):
    seed = data["pool_seed"]
    size = len(data["seeds"])
    total = len(data["matches"])
    lines = [
        "# v3 版本对战", "",
        f"四组对阵共用 {size} 个随机地图种子，每场交换出生点各打一局，共 {total} 场、"
        f"{2 * total} 局。种子池编号为 `{seed}`。逐场核验了裁判判定及完整回放。",
        "",
        "| 对手 | 整场胜/负 | 整场胜率 | 单局胜/负 | 比分胜/负/同分 | "
        "换位 2胜/1胜1负/2负 | 平均单局分差 |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for name, stats in data["by_opponent"].items():
        margin = stats["mean_leg_margin"]
        mean_text = f"{margin:+.2f}" if margin is not None else "无"
        lines.append(
            f"| {label(name)} | {counts(stats['matches'], ('wins', 'losses'))} | "
            f"{stats['matches'].get('wins', 0) / size:.1%} | "
            f"{counts(stats['games'], ('wins', 'losses'))} | "
            f"{counts(stats['score_games'], ('wins', 'losses', 'ties'))} | "
            f"{counts(stats['official_pairs'], ('2-0', '1-1', '0-2'))} | {mean_text} |"
        )
    lines.extend([
        "",
        "各项均从 v3 视角统计。比分和平均分差只计正常结束的单局，"
        "换位胜负分布按裁判的单局胜负判定。双败、待裁定和技术异常另列在明细中。",
        "", "## 决胜依据", "",
        "| 对手 | 整场 胜局数/总分/领先回合/耗时 | 单局 比分/领先回合/耗时 | "
        "耗时决胜场 胜/负 | 技术局 | 请求错误 v3/对手 |",
        "| --- | ---: | ---: | ---: | ---: | ---: |",
    ])
    for name, stats in data["by_opponent"].items():
        game_reasons = stats["game_reasons"]
        tech = stats["score_games"].get("technical", 0)
        lines.append(
            f"| {label(name)} | "
            f"{counts(stats['match_reasons'], REASON_KEYS[:4])} | "
            f"{counts(game_reasons, REASON_KEYS[1:4])} | "
            f"{counts(stats['timed_matches'], ('wins', 'losses'))} | "
            f"{tech} | {'/'.join(map(str, stats['errors']))} |"
        )
    names = " ".join((CHALLENGER, *OPPONENTS))
    lines.extend([
        "", "[种子、策略哈希、逐场结果和回放文件名](results.json)", "",
        "## 复现", "",
        "从材料包根目录运行。实时搜索预算会随机器负载和系统调度变化，同种子重跑时比分可能变化。",
        "", "```powershell",
        f"python -B bots/team097/tools/run_league.py {names} --only-new {CHALLENGER} "
        f"--seed {seed} --count {size} --workers 1",
        f"python -B bots/team097/tools/report_v3_matches.py --seed {seed} --count {size}",
        "```", "",
    ])
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seed", type=int, required=True)
    parser.add_argument("--count", type=int, default=50)
    parser.add_argument("--output-dir", type=Path, default=REPO / "docs" / "v3-matches")
    args = parser.parse_args()
    if not 0 < args.count <= 2**30 - 10000:
        parser.error("provide a valid positive map count")
    try:
        seeds = random.Random(args.seed).sample(range(10000, 2**30), args.count)
        run = league_directory(args.seed, args.count)
        rows = load_rows(run / "results", seeds, PAIRS, verify_replays=True)
        hashes = {}
        for name in (CHALLENGER, *OPPONENTS):
            expected = (run / f"{name}.sha256").read_text().strip()
            source = KIT / "bots" / name / "strategy.hpp"
            require(hashlib.sha256(source.read_bytes()).hexdigest() == expected,
                    f"{name} strategy does not match the league snapshot")
            hashes[name] = expected
        statistics = {
            name: summarize([row for row in rows if row["players"][1] == name])
            for name in OPPONENTS
        }
        data = {
            "format": "team097-v3-matches-v1", "pool_seed": args.seed, "seeds": seeds,
            "sha256": hashes, "by_opponent": statistics, "matches": rows,
        }
        args.output_dir.mkdir(parents=True, exist_ok=True)
        (args.output_dir / "README.md").write_text(render(data), encoding="utf-8")
        (args.output_dir / "results.json").write_text(
            json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8"
        )
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
