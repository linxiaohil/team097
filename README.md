# team097

当前参赛策略为 v1.3。四个 Git 标签 `v1.0`、`v1.1`、`v1.2`、`v1.3` 分别保存可独立提交的策略源码。

## 版本变化

| 版本 | 主要变化 |
| --- | --- |
| v1.0 | 原版策略，作为后续版本的基准。 |
| v1.1 | 修正最后一回合的决策，以及加速时跨过拐点后继续执行旧路径的问题。闭合线路时检查加速带来的第二步。 |
| v1.2 | 按朝向和完整回合估算双方到达时间，拦截前估算对手何时收线。在己方领地内也会向有扩张空间的边界移动。 |
| v1.3 | 搜索短距离出线方案，根据缺陷和当前位置选择返程，并提高争夺对手领地的估值。 |

## 对战结果

下面三组对战使用同一批预留的 16 个地图种子（2001 至 2016）。每个种子打一场，同图交换出生点各打一局。胜负和分差均从左侧策略的视角统计，整场胜负由引擎按比赛规则判定。

| 对阵 | 整场胜–负（16 场） | 单局胜–负（32 局） | 平均每局分差 |
| --- | ---: | ---: | ---: |
| v1.3 对 v1.0 | 13–3 | 19–13 | +258.53 |
| v1.3 对 v1.2 | 9–7 | 17–15 | +44.62 |
| v1.2 对 v1.0 | 13–3 | 22–10 | +171.19 |

v1.3 对原版取得了更大的平均分差，但 v1.2 对原版赢的单局更多。两者直接交手时 v1.3 小幅领先，因此选 v1.3 参赛并保留 v1.2 供比较。结果反映本地地图和这些对手，远程天梯表现仍待验证。

迭代阶段使用种子 7、29、61、78、137、211，并用 1001 至 1012 中的种子额外检验 v1.2。开发和最终比较合计 84 场、168 局，全部正常完成，协议错误为零。

## 运行与回放

在 player-kit 根目录使用 Python 3.9+、CMake 3.16+ 和 C++17 工具链运行。Windows 使用 MinGW 时，将 `g++` 和 `mingw32-make` 加入 PATH。

```powershell
python -m engine team097 baseline -seed 42
python -m engine team097_v1.3 team097_v1.2 -seed 2001
```

本地的 `baseline` 与 v1.0 策略逐字节相同。每场对战在 `record` 下生成 JSON，双击材料包根目录的 `index.html` 即可选择回放。

远程提交使用仓库根目录的 `bot.json`、`CMakeLists.txt` 和 `strategy.hpp`。策略通过 `Strategy(const bot_sdk::InitState&)` 初始化，每回合由 `std::string act(const bot_sdk::TurnState&)` 返回方向。

参考策略源码见 [Sonnet 5](https://arena.meowllm.top/ep1/source.html#sonnet-5)、[GPT-6 Astra](https://arena.meowllm.top/ep1/source.html#gpt-6-astra) 和 [Opus 5.5](https://arena.meowllm.top/ep1/source.html#opus-5.5)。
