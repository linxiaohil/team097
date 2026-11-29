# 抢地对手专项对战

本地使用材料包内的平台初赛地图生成器和裁判。同一种子交换双方出生位置各打一局。单局先看终局比分；整场先比胜局数，打平后依次比总分、累计领先回合和总耗时。文中双胜、双负均按两局终局比分计算。每种地形抽取相同数量，实战平台的地形频率和榜首对手的具体实现未知。

**v2** 是大圈反夺地版，历史记录使用 `team097_sweep`。**v3** 是基于 v2 的领地内拦截版，历史记录使用 `team097_patrol`。本地对战可用 `team097_v2` 和 `team097_v3`，默认参赛入口 `team097` 使用 v3。本页的复跑命令沿用历史策略目录名，以便直接复核已有结果。

## 第一轮筛选

四个候选均从反夺地策略派生。在五种地形上各取一张图，每格为严格按终局比分取得的胜局数，分母为 10。

| 候选及源码说明 | v1.0 | v1.5 | 开局抢地 |
| --- | ---: | ---: | ---: |
| [双边分差估值](../../experiments/score_iteration/bots/team097_margin/README.md) | 5 | 2 | 2 |
| [预测对手闭合](../../experiments/score_iteration/bots/team097_threat/README.md) | 4 | 6 | 3 |
| [趁对手回家时抢地](../../experiments/score_iteration/bots/team097_tempo/README.md) | 2 | 5 | 5 |
| [v2 大圈反夺地](../../experiments/score_iteration/bots/team097_sweep/README.md) | 6 | 6 | 6 |

大圈反夺地提高了每个闭环的固定成本，让一次能收回更多领地的路线有更高的入选机会，也扩大了随机路线搜索。五种地形的开发种子依次为 672725、699442、572044、950713、663032。在查看下面十张图的结果前，选定此版并冻结源码。[逐图筛选结果](development.json)

## 十张新图

方块、长廊、墙、开阔、混合各两张。种子按这个顺序分两组，第一组为 293492、639858、57072、724574、494773，第二组为 939047、881600、881450、411552、573625。每行 10 场、20 局。平均分差为左方终局分减右方终局分。

| 左方 | 对手 | 比分胜–负–平 | 双胜图 | 双负图 | 正式整场胜–负 | 每局平均分差 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 大圈反夺地 | v1.5 | 12–8–0 | 5 | 3 | 6–4 | +273.55 |
| 大圈反夺地 | v1.0 | 10–10–0 | 4 | 4 | 6–4 | +33.50 |
| v1.5 | v1.0 | 9–11–0 | 2 | 3 | 2–8 | −138.05 |
| 大圈反夺地 | 持续抢地 | 12–8–0 | 3 | 1 | 8–2 | +375.95 |
| v1.5 | 持续抢地 | 8–11–1 | 1 | 3 | 7–3 | +45.65 |
| 大圈反夺地 | 开局抢地 | 11–9–0 | 2 | 1 | 4–6 | +31.35 |
| v1.5 | 开局抢地 | 12–8–0 | 5 | 3 | 7–3 | +272.10 |
| 大圈反夺地 | 切线优先 | 12–8–0 | 3 | 1 | 6–4 | +82.65 |
| v1.5 | 切线优先 | 10–10–0 | 3 | 3 | 6–4 | +32.35 |

大圈版对开局抢地有 7 张图打成一胜一负，其中 5 张输在两局总分。v1.5 对持续抢地有一局终局同分，按领先回合判负。这批比赛没有通过总耗时决出整场胜负。三份 JSON 均列出了每个座位的分差、裁判决胜依据及回放文件名。[候选](holdout.json) · [v1.5 同图对照](baseline.json) · [持续抢地补测](raid.json)

## 一张双负图的回放

在根目录打开 `index.html`，选择 `20261129T085732Z_league_team097_sweep_spar_raid_early_573625.json`。第一局第 441 回合，对手一次闭合夺走我方 156 格，分差由 +184 变为 −124；第 501 回合又夺走 161 格，最终落后 400 分。换座后第 443 回合，对手夺走 206 格，分差从 +112 变为 −296；第 562 回合又夺走 185 格，最终落后 599 分。归属变化按相邻两帧逐格核对，裁判的闭合收益还包括本次加入的其他格子。

## v3 领地内拦截与再次验证

[领地内拦截版](../../experiments/score_iteration/bots/team097_patrol/README.md)跟踪敌方轮廓在己方领地内经过的格子，侵入较深时扩大可切线的搜索范围。对手可能随时回家时，允许在己方领地内提前靠近。源码在查看以下十张图之前冻结，测试期间未作改动。第一组种子依次为 938498、796578、477713、956081、126858，第二组为 794915、371844、445099、862739、842978。两组均按方块、长廊、墙、开阔、混合排列。

| 左方 | 对手 | 第一组比分胜局 /10 | 第二组比分胜局 /10 | 双胜 / 双负图 | 正式整场胜–负 | 每局平均分差 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 领地内拦截 | v1.5 | 8 | 7 | 5 / 0 | 8–2 | +293.50 |
| 领地内拦截 | 开局抢地 | 9 | 5 | 5 / 1 | 9–1 | +238.50 |
| 大圈反夺地 | 开局抢地 | 5 | 6 | 3 / 2 | 6–4 | +29.30 |
| v1.5 | 开局抢地 | 5 | 8 | 4 / 1 | 7–3 | +96.95 |
| 领地内拦截 | 持续抢地 | 4 | 8 | 4 / 2 | 5–5 | +102.10 |
| 大圈反夺地 | 持续抢地 | 7 | 6 | 5 / 2 | 6–4 | +250.20 |
| v1.5 | 持续抢地 | 5 | 6 | 3 / 2 | 5–5 | +68.60 |

第二组另外各打五场，领地内拦截对 v1.0 比分 7 胜 3 负，整场 4 胜 1 负，平均 +150 分。对切线优先陪练比分 5 胜 5 负，整场 3 胜 2 负，平均 +93 分。[抢地同图对照](patrol-raids.json) · [直接对 v1.5](patrol-direct.json) · [补测 v1.0 与切线](patrol-controls.json)

本轮将领地内拦截升为默认参赛版。它对开局抢地有五张图两局全胜，另有四张图打成一胜一负后靠两局总分获胜。大圈版适合挑战持续抢地对手。对切线优先只测了五张图，选版依据主要来自对 v1.5 和两类抢地陪练的换位对战。全轮 25 个不同种子、230 场、460 局，双方累计请求错误为零。459 局由终局比分决胜，1 局按累计领先回合决胜，全部整场结果均在比较耗时前确定。线上排名仍需实战检验。

## 复跑

新检出仓库时从材料包根目录将 `bots/team097/experiments/score_iteration/bots` 中所需的策略目录复制到 `bots/`。v1.0 与 v1.5 可按主 README 从冻结标签恢复。脚本逐个编译、逐场运行；实测将编译和比赛进程限制到两个逻辑 CPU，设置低于正常的调度优先级，每次只用一个编译作业。

```powershell
$env:CMAKE_BUILD_PARALLEL_LEVEL = '1'
python -B bots/team097/tools/run_sparring.py team097_margin team097_threat team097_tempo team097_sweep --opponents team097_v1.0 team097_v1.5 spar_raid_early
python -B bots/team097/tools/run_sparring.py team097_sweep --opponents team097_v1.0 team097_v1.5 spar_raid_early spar_attack_v2 --skip-per-style 2 --maps-per-style 2
python -B bots/team097/tools/run_sparring.py team097_v1.5 --opponents team097_v1.0 spar_raid_early spar_attack_v2 --skip-per-style 2 --maps-per-style 2
python -B bots/team097/tools/run_sparring.py team097_sweep team097_v1.5 --opponents spar_raid --skip-per-style 2 --maps-per-style 2
python -B bots/team097/tools/run_sparring.py team097_patrol team097_sweep team097_v1.5 --opponents spar_raid spar_raid_early --skip-per-style 4
python -B bots/team097/tools/run_sparring.py team097_patrol --opponents team097_v1.5 --skip-per-style 4
python -B bots/team097/tools/run_sparring.py team097_patrol team097_sweep team097_v1.5 --opponents spar_raid spar_raid_early --skip-per-style 5
python -B bots/team097/tools/run_sparring.py team097_patrol --opponents team097_v1.5 team097_v1.0 spar_attack_v2 --skip-per-style 5
```

换用 `report_score_pairs.py` 并保留相同的位置参数和地图参数，可从已保存的比赛重建对应比分统计。引擎将同一源码哈希和种子的已有结果用于继续中断的批次。候选搜索含真实时间预算，因此新打的对局可能随机器负载出现差异。
