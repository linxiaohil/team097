# team097

## 独立策略下载

每个标签都把该版的策略源码、CMake 片段、平台清单和中文说明放在根目录，解压后可装入 player-kit 的 `bots` 目录。

| 综合排名 | 版本 | 策略特点 | 文档 | 完整版本 |
| ---: | --- | --- | --- | --- |
| 1 | c12 | 从两侧搜索四边闭环，用洪泛填充估算可夺领地。 | [设计与实测](docs/releases/c12.md) | [下载 ZIP](https://github.com/linxiaohil/team097/archive/refs/tags/strategy-c12.zip) |
| 2 | v3 | 根据敌线侵入价值，比较领地内拦截与继续围地的收益。 | [设计与实测](docs/releases/v3.md) | [下载 ZIP](https://github.com/linxiaohil/team097/archive/refs/tags/strategy-v3.zip) |
| 3 | b2 | 结合每格受击窗口和对手的切线倾向调整围地风险。 | [设计与实测](docs/releases/b2.md) | [下载 ZIP](https://github.com/linxiaohil/team097/archive/refs/tags/strategy-b2.zip) |

独立的[路线学习实验](experiments/route_learning/README.md)包含手工、线性、小型神经网络和两回合近身搜索四种方案，以及训练数据、权重和 240 局实战结果。

当前参赛策略为 **v3 领地内拦截**，本地对战可使用 `team097` 或 `team097_v3`。它由 **v2 大圈反夺地** 派生。在十张新的平台生成地图上换位对战，v3 对 v1.5 取得 8 场胜利，对开局抢地取得 9 场胜利。原版 v1.0 继续作为本地 baseline。[选版依据与回放](docs/score-iteration/README.md)

## 版本变化

c 系列的 c12 在 50 张独立平台生成地图上对 v1.5、v3、b2 的换位整场胜率分别为 72%、52%、52%。[候选与验收报告](docs/c-series/README.md)

b 系列探索了路线规划、对手切线偏好和从回放学习收线时机。对两类抢地陪练，b2 在 30 张独立随机地图上分别赢得 25 场，对 v3 赢得 7 场。默认参赛版继续使用 v3。[独立对战与选版依据](docs/b-series/README.md)

| 版本 | 主要变化 |
| --- | --- |
| [v1.0](docs/versions/v1.0.md) | 原版策略，作为后续版本的基准。 |
| [v1.1](docs/versions/v1.1.md) | 修正最后一回合的决策和加速跨过拐点后的剩余路线。 |
| [v1.2](docs/versions/v1.2.md) | 按朝向和完整回合估算到达、拦截及返程时间，主动接近领地边界。 |
| [v1.3](docs/versions/v1.3.md) | 搜索短距离出线方案，根据缺陷和当前位置选择返程，并提高争夺对方领地的估值。 |
| [v1.4](docs/versions/v1.4.md) | 从 v1.3 改进规则判断，区分加速回合的两个移动步，排除永久校准区，分别计算双方露边成本。 |
| [v1.5](docs/versions/v1.5.md) | 从 v1.3 独立派生，比较多个领地边界出发点，将接近边界的时间计入闭环收益率。 |
| [v2 大圈反夺地](docs/versions/v2.md) | 提高大面积夺地闭环的优先级，扩大候选路线搜索。历史回放名为 `team097_sweep`。 |
| [v3 领地内拦截](docs/versions/v3.md) | 敌方轮廓深入己方领地时提前靠近并寻找拦截机会。历史回放名为 `team097_patrol`。 |

## 六版本联赛

48 张随机地图，每对版本同图换位，共 720 场、1440 局。按初赛胜局数，v1.5 以 294 胜列第一，v1.4 以 290 胜列第二。v1.5 对原版为 70 胜 26 负，对 v1.4 为 41 胜 55 负。两者的总胜局差按地图重抽样所得 95% 区间为 −38 至 +47，本地样本尚不能区分两者的长期排名。[完整排名及交手表](docs/league.md) · [逐场结果](docs/league-results.json)

联赛中有一局 v1.0 因进程退出判负，复查未能稳定重现。中断前损坏的 18 份比赛记录已备份，正式统计使用同一版本和种子重赛所得的完整回放。远程官方地图和线上对手另行验证。[退出记录](docs/v1.0-exit.md)

参考 GPT-6 Sol 和 Opus 5.5 的多出发点规划后，另写了简化的矩形策略作为对照。它在四张开发地图上对 v1.3、v1.5 各为 0 胜 8 负。这是简化实现的成绩。v1.5 将多出发点搜索接到了原有的绕障返程和拦截策略上。[参考实现和逐局比分](references/reference_sol/README.md)

## v1.0 至 v1.3 的历史对战

下面三组对战使用同一批预留的 16 个地图种子（2001 至 2016）。每个种子打一场，同图交换出生点各打一局。胜负和分差均从左侧策略的视角统计，整场胜负由引擎按比赛规则判定。

| 对阵 | 整场胜–负（16 场） | 单局胜–负（32 局） | 平均每局分差 |
| --- | ---: | ---: | ---: |
| v1.3 对 v1.0 | 13–3 | 19–13 | +258.53 |
| v1.3 对 v1.2 | 9–7 | 17–15 | +44.62 |
| v1.2 对 v1.0 | 13–3 | 22–10 | +171.19 |

v1.3 对原版取得了更大的平均分差，但 v1.2 对原版赢的单局更多。当时两者直接交手时 v1.3 小幅领先，因此成为下一轮迭代的起点。

迭代阶段使用种子 7、29、61、78、137、211，并用 1001 至 1012 中的种子额外检验 v1.2。开发和最终比较合计 84 场、168 局，全部正常完成，协议错误为零。

## 运行与回放

在 player-kit 根目录使用 Python 3.9+、CMake 3.16+ 和 C++17 工具链运行。Windows 使用 MinGW 时，将 `g++` 和 `mingw32-make` 加入 PATH。

```powershell
python -m engine team097 baseline -seed 42
python -m engine team097_v2 team097_v3 -seed 42
python -m engine team097_v1.5 team097_v1.4 -seed 2001
```

本地的 `baseline` 与 v1.0 策略逐字节相同。每场对战在 `record` 下生成 JSON，双击材料包根目录的 `index.html` 即可选择回放。

新平台裁判上的四种风格陪练、三个参赛候选和换位实测见[陪练评测](docs/sparring/README.md)。

五个新候选在平台生成地图上对抗抢地策略的表现、同图换位分差及选版依据见[专项对战报告](docs/score-iteration/README.md)。

新检出的仓库放在材料包的 `bots/team097`。如需从 Git 标签重建某个本地对手，可从材料包根目录运行 `git -C bots/team097 worktree add --detach ../team097_v1.4 v1.4`，对其他版本替换目录名和标签。简化参考策略位于仓库内的 `references/reference_sol`，复制到材料包的 `bots/reference_sol` 即可对战。已有目录可直接使用。

远程提交使用仓库根目录的 `bot.json`、`CMakeLists.txt` 和 `strategy.hpp`。策略通过 `Strategy(const bot_sdk::InitState&)` 初始化，每回合由 `std::string act(const bot_sdk::TurnState&)` 返回方向。

参考策略源码见 [Sonnet 5](https://arena.meowllm.top/ep1/source.html#sonnet-5)、[GPT-6 Astra](https://arena.meowllm.top/ep1/source.html#gpt-6-astra) 和 [Opus 5.5](https://arena.meowllm.top/ep1/source.html#opus-5.5)。
