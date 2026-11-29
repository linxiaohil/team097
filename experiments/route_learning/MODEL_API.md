# 路线评分接口

样本文件 `dataset.jsonl.gz` 每行是一组同局面分支，至少包含 `seed`、`split`（train、valid、test）和 `candidates`。每个候选包含 24 维 `features` 与数值 `target`，越大越好。训练集统计量和模型权重写入 `weights.hpp`。

缺省 C++ 模型接口为 `route_weights::score(const std::array<float,24>& features, bool neural)`。false 使用线性模型，true 使用两层 32 单元的 ReLU 网络。权重仅供推理，策略接入标准 SDK。
