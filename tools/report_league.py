"""Verify and publish the local round-robin results after all matches finish."""
from __future__ import annotations

import argparse
import hashlib
import json
import random
import sys
from collections import Counter
from itertools import combinations
from pathlib import Path

KIT = Path(__file__).resolve().parents[3]
REPO = KIT / "bots" / "team097"
sys.path.insert(0, str(KIT))

from engine.game import MAX_TURNS
from engine.match import summarize, tiebreak
from engine.runtime import TURN_MS

DEFAULT_NAMES = tuple(f"team097_v1.{i}" for i in range(6))


def require(condition, message):
    if not condition:
        raise ValueError(message)


def label(name):
    return name.removeprefix("team097_")


def validate_game(game):
    result, turns = game["result"], game["turns"]
    for key in ("score", "lead_turns", "time_us", "errors"):
        require(len(result[key]) == 2 and all(type(x) is int for x in result[key]),
                f"{key} must be a pair of integers")
    require(type(turns) is int and 0 <= turns <= MAX_TURNS, "invalid turn count")
    require(result["winner"] in (0, 1, None), "invalid seat for game winner")
    lead, elapsed, errors = (result[k] for k in ("lead_turns", "time_us", "errors"))
    require(min(lead) >= 0 and sum(lead) <= turns, "invalid leading turns")
    require(min(elapsed) >= 0 and min(errors) >= 0, "invalid timing or error count")
    if result["status"] == "normal":
        require(turns == MAX_TURNS and max(errors) < 10 and max(elapsed) <= TURN_MS * 1000 * turns,
                "normal game has invalid turns, timing or errors")
        require((result["winner"], result["reason"]) ==
                tiebreak(result["score"], lead, elapsed), "incorrect single-game tiebreak")
    else:
        require(result["status"] == "technical" and turns < MAX_TURNS, "unexpected game status")
        expected = "double_loss" if result["winner"] is None else "forfeit"
        require(result["reason"] == expected, "incorrect technical result")
        require(result["winner"] is None or errors[result["winner"]] < 10,
                "technical game awarded to a player with ten errors")


def validate_replay(path, row):
    replay = json.loads(path.read_text(encoding="utf-8"))
    for key in ("seed", "players", "result"):
        require(replay[key] == row[key], f"replay {key} differs")
    require(replay["format"] == "beam-match-v1" and replay["max_turns"] == MAX_TURNS and
            replay["build_errors"] == [None, None] and len(replay["games"]) == 2,
            "invalid replay metadata")
    for source, summary in zip(replay["games"], row["games"]):
        require(source["seats"] == summary["seats"] and source["result"] == summary["result"],
                "replay game summary differs")
        require(len(source["frames"]) == summary["turns"] + 1 and
                all(frame["turn"] == i for i, frame in enumerate(source["frames"])),
                "replay frames have missing or unordered turns")
        final = source["frames"][-1]
        for key in ("score", "lead_turns"):
            require(final[key] == source["result"][key], f"replay final-frame {key} differs")


def load_rows(directory, seeds, pairs, verify_replays):
    expected = {(seed, pair) for seed in seeds for pair in pairs}
    replay_names = set()
    rows = {}
    for path in sorted(directory.glob("*.json")):
        try:
            row = json.loads(path.read_text(encoding="utf-8"))
            key = (row["seed"], tuple(row["players"]))
            require(key in expected, f"seed or pairing outside the requested league: {key}")
            require(key not in rows, f"duplicate match: {key}")
            require([g["seats"] for g in row["games"]] == [[0, 1], [1, 0]],
                    "match must contain exactly two games with exchanged seats")
            for game in row["games"]:
                validate_game(game)
            require(row["result"] == summarize(row["games"]), "incorrect match result")
            replay = row["replay"]
            require(Path(replay).name == replay and replay not in replay_names and
                    (KIT / "record" / replay).is_file(), f"missing or repeated replay: {replay}")
            if verify_replays:
                validate_replay(KIT / "record" / replay, row)
            replay_names.add(replay)
            rows[key] = row
        except (KeyError, TypeError, AttributeError, ValueError) as error:
            raise ValueError(f"{path.name}: {error}") from error
    missing = expected - rows.keys()
    require(not missing, f"incomplete league: {len(rows)}/{len(expected)} matches. "
                         f"First missing: {sorted(missing)[:3]}")
    return [rows[seed, pair] for seed in seeds for pair in pairs]


def stats():
    return dict(wins=0, losses=0, games_pending=0, match_wins=0, match_losses=0,
                match_pending=0, match_double_losses=0, margin=0, normal=0, errors=0)


def accumulate(rows, names, pairs):
    ranking = {name: stats() for name in names}
    direct = {pair: {n: stats() for n in pair} for pair in pairs}
    wins_by_seed = {name: Counter() for name in names}
    reasons = {"game": Counter(), "match": Counter()}
    for row in rows:
        pair, match = tuple(row["players"]), row["result"]
        reasons["match"][match["reason"]] += 1
        for p, name in enumerate(pair):
            wins_by_seed[name][row["seed"]] += match["wins"][p]
            for counts in (ranking[name], direct[pair][name]):
                counts["wins"] += match["wins"][p]
                counts["losses"] += match["losses"][p]
                winner = match["winner"]
                if winner is not None:
                    counts["match_wins" if winner == p else "match_losses"] += 1
                else:
                    counts["match_double_losses" if match["reason"] == "double_loss"
                           else "match_pending"] += 1
                for game in row["games"]:
                    result = game["result"]
                    seat = game["seats"].index(p)
                    counts["errors"] += result["errors"][seat]
                    counts["games_pending"] += result["reason"] == "adjudication"
                    if result["status"] == "normal":
                        counts["margin"] += result["score"][seat] - result["score"][1 - seat]
                        counts["normal"] += 1
        reasons["game"].update(game["result"]["reason"] for game in row["games"])
    ordered = sorted(names, key=lambda name: (-ranking[name]["wins"], ranking[name]["losses"], name))
    return ordered, ranking, direct, wins_by_seed, reasons


def bootstrap_lead(seeds, left, right, wins_by_seed):
    # Resample maps as blocks so neither the two seats nor other matches on
    # the same map are treated as independent observations.
    gaps = [wins_by_seed[left][seed] - wins_by_seed[right][seed] for seed in seeds]
    rng = random.Random(824639)
    draws = sorted(sum(rng.choices(gaps, k=len(gaps))) for _ in range(10000))
    return draws[250], draws[9749]


def render(seeds, seed, ordered, ranking, direct, wins_by_seed, reasons, replay_verified, hashes):
    total = len(seeds) * len(direct)
    first, second = ordered[:2]
    low, high = bootstrap_lead(seeds, first, second, wins_by_seed)
    lead = ranking[first]["wins"] - ranking[second]["wins"]
    timing_games = reasons["game"]["time_us"]
    timing_matches = reasons["match"]["time_us"]
    errors = sum(counts["errors"] for counts in ranking.values())
    replay_check = ("读取并核对完整回放的元数据、回合序列及终局得分"
                    if replay_verified else "核对每场完整回放文件存在")
    lines = [
        "# 版本循环赛", "",
        f"从随机种子池抽取 {len(seeds)} 张地图。每对版本在每张图各打一场，"
        f"第二局交换出生点。共 {total} 场、{2 * total} 局。"
        "下表按比赛规则的初赛口径，依次比较单局胜局数和负局数。版本共用一个队伍编号，"
        "前两项相同以版本目录名排序。整场胜负按天梯两局合计判定。", "",
        f"核对了全部对阵、地图种子、两边座位和胜负计算，并{replay_check}。"
        f"累计记录 {errors} 次协议错误。单局和整场分别有 {timing_games} 局、{timing_matches} 场"
        "由响应时间决定。响应时间包含本机进程往返与系统调度。", "",
        "| 名次 | 版本 | 单局胜 | 单局负 | 单局待裁定 | 整场胜 | 整场负 | 整场双败 | 整场待裁定 | 平均每局分差 | 协议错误 |",
        "| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for i, name in enumerate(ordered, 1):
        row = ranking[name]
        margin = f"{row['margin'] / row['normal']:+.2f}" if row["normal"] else "—"
        lines.append(f"| {i} | {label(name)} | {row['wins']} | {row['losses']} | {row['games_pending']} | "
                     f"{row['match_wins']} | {row['match_losses']} | {row['match_double_losses']} | "
                     f"{row['match_pending']} | {margin} | {row['errors']} |")
    lines += [
        "",
        f"{label(first)} 比 {label(second)} 多 {lead} 个胜局。以整张地图为单位重抽样 10,000 次，"
        f"这一胜局差的 95% 百分位区间为 [{low:+d}, {high:+d}]。"
        "该区间描述这两个版本在本地随机地图上的波动，版本名次由本批样本决定。", "",
        "## 直接交手", "",
        "每行从左侧版本视角统计。平均分差仅计正常结束的单局。"
        "胜负栏未覆盖全部场次时，可在逐场明细中查看双败或待裁定记录。", "",
        "| 对阵 | 单局胜–负 | 整场胜–负 | 平均每局分差 |",
        "| --- | ---: | ---: | ---: |",
    ]
    for (left, right), counts in direct.items():
        row = counts[left]
        margin = f"{row['margin'] / row['normal']:+.2f}" if row["normal"] else "—"
        lines.append(f"| {label(left)} 对 {label(right)} | {row['wins']}–{row['losses']} | "
                     f"{row['match_wins']}–{row['match_losses']} | {margin} |")
    names = list(hashes)
    args = " ".join(names) + f" --seed {seed} --count {len(seeds)}"
    lines += [
        "", "## 复现", "",
        "在本地材料包根目录运行以下命令。比赛脚本保留完整 JSON 回放，"
        "汇总脚本生成这份文档和可复核的逐场明细。策略会随实时计算预算和操作系统调度变化，"
        "同一地图种子重跑时，动作及用时可能略有差异。", "",
        "```powershell",
        f"python -B bots/team097/tools/run_league.py {args}",
        f"python -B bots/team097/tools/report_league.py {args} --verify-replays",
        "```", "",
        "[逐场明细及种子列表](league-results.json)", "",
        "| 版本 | 参赛源码 SHA-256 |", "| --- | --- |",
        *(f"| {label(name)} | `{sha}` |" for name, sha in hashes.items()), "",
    ]
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("names", nargs="*", default=DEFAULT_NAMES)
    parser.add_argument("--seed", type=int, default=20261129)
    parser.add_argument("--count", type=int, default=48)
    parser.add_argument("--verify-replays", action="store_true")
    parser.add_argument("--check", action="store_true", help="verify and print the report without writing")
    args = parser.parse_args()

    names = args.names
    if (len(names) < 2 or len(names) != len(set(names)) or
            any(Path(n).name != n for n in names) or not 0 < args.count <= 2**30 - 10000):
        parser.error("provide distinct bot directory names and a positive map count")
    seeds = random.Random(args.seed).sample(range(10000, 2**30), args.count)
    run = KIT / "build" / f"league-{args.seed}-{args.count}"
    pairs = list(combinations(names, 2))
    try:
        rows = load_rows(run / "results", seeds, pairs, args.verify_replays)
        hashes = {name: (run / (name + ".sha256")).read_text().strip() for name in names}
        for name, expected in hashes.items():
            strategy = KIT / "bots" / name / "strategy.hpp"
            require(hashlib.sha256(strategy.read_bytes()).hexdigest() == expected,
                    f"{name} strategy does not match the league snapshot")
        ordered, ranking, direct, wins_by_seed, reasons = accumulate(rows, names, pairs)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")

    report = render(seeds, args.seed, ordered, ranking, direct, wins_by_seed, reasons,
                    args.verify_replays, hashes)
    if args.check:
        if hasattr(sys.stdout, "reconfigure"):
            sys.stdout.reconfigure(encoding="utf-8")
        print(report)
        return
    data = dict(format="team097-league-v1", pool_seed=args.seed, seeds=seeds, players=names,
                sha256=hashes, ranking=ordered, stats=ranking, reasons=reasons, matches=rows)
    (REPO / "docs" / "league.md").write_text(report, encoding="utf-8")
    (REPO / "docs" / "league-results.json").write_text(
        json.dumps(data, separators=(",", ":")) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
