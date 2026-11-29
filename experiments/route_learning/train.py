"""Train matched linear and 24-32-32-1 route rankers with NumPy."""
import gzip
import hashlib
import json
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parent
DATA = ROOT / "dataset.jsonl.gz"


def dataset():
    with gzip.open(DATA, "rt", encoding="utf-8") as stream:
        rows = [json.loads(line) for line in stream if line.strip()]
    subsets = {}
    used = set()
    for part in ("train", "valid", "test"):
        groups = [r for r in rows if r["split"] in (part, "val" if part == "valid" else part)]
        seeds = {r["seed"] for r in groups}
        if not groups or seeds & used:
            raise ValueError("Empty split or overlapping map seeds")
        used.update(seeds)
        subsets[part] = []
        for row in groups:
            routes = row["candidates"]
            x = np.asarray([c["features"] for c in routes], dtype=float)
            y = np.asarray([c["target"] for c in routes], dtype=float)
            if x.shape != (len(y), 24) or len(y) < 2 or not np.isfinite(x).all() or not np.isfinite(y).all():
                raise ValueError("Invalid decision group")
            subsets[part].append((x, y))
    if sum(map(len, subsets.values())) != len(rows):
        raise ValueError("Unknown split")
    return subsets


def evaluate(groups, predict):
    regrets, hits = [], []
    for x, y in groups:
        chosen = int(np.argmax(predict(x)))
        regrets.append(float(y.max() - y[chosen]))
        hits.append(bool(y[chosen] == y.max()))
    return {"mean_regret": float(np.mean(regrets)), "best_fraction": float(np.mean(hits)),
            "groups": len(hits)}


def centered_batch(groups, ids, params):
    xs = [groups[i][0] for i in ids]
    ys = [groups[i][1] for i in ids]
    sizes = np.asarray([len(y) for y in ys])
    starts = np.cumsum(sizes) - sizes
    pred, layers = forward(np.concatenate(xs), params)
    errors = pred[:, 0] - np.concatenate(ys)
    means = np.add.reduceat(errors, starts) / sizes
    delta = ((errors - np.repeat(means, sizes)) / np.repeat(sizes, sizes) / len(ids))[:, None]
    grads = []
    for j in range(len(params) - 2, -1, -2):
        a = layers[j // 2]
        grads[:0] = [a.T @ delta + 1e-4 * params[j], delta.sum(axis=0)]
        if j:
            delta = (delta @ params[j].T) * (a > 0)
    return grads


def forward(x, params):
    layers = []
    for k in range(0, len(params), 2):
        layers.append(x)
        x = x @ params[k] + params[k + 1]
        if k + 2 < len(params):
            x = np.maximum(x, 0)
    return x, layers


def train(groups, valid, widths, scale):
    rng = np.random.default_rng(47621)
    params = []
    for n, m in zip(widths, widths[1:]):
        params.extend([rng.normal(0, np.sqrt(2 / n), (n, m)), np.zeros(m)])
    scaled = [(x, y / scale) for x, y in groups]
    first = [np.zeros_like(p) for p in params]
    second = [np.zeros_like(p) for p in params]
    best_quality, selected = None, None
    step = 0
    for epoch in range(1, 101):
        order = rng.permutation(len(groups))
        for start in range(0, len(order), 32):
            grads = centered_batch(scaled, order[start:start + 32], params)
            step += 1
            for i, grad in enumerate(grads):
                first[i] = .9 * first[i] + .1 * grad
                second[i] = .999 * second[i] + .001 * grad * grad
                params[i] -= .003 * (first[i] / (1 - .9**step)) / (np.sqrt(second[i] / (1 - .999**step)) + 1e-8)
        metrics = evaluate(valid, lambda x: forward(x, params)[0][:, 0])
        quality = (metrics["mean_regret"], -metrics["best_fraction"])
        if best_quality is None or quality < best_quality:
            selected = ([p.copy() for p in params], epoch)
            best_quality = quality
    return selected


def export(mean, std, fits):
    parts = ["#pragma once", "#include <array>", "#include <algorithm>", "namespace route_weights {"]
    def vector(name, values):
        vals = [f"{v:.12e}f" for v in values.ravel()]
        # Wrap arrays so individual weights can be inspected in a source diff.
        body = ",\n".join("    " + ", ".join(vals[i:i+6]) for i in range(0, len(vals), 6))
        parts.append(f"inline constexpr float {name}[] = {{\n{body}\n}};")
    vector("mean", mean)
    vector("scale", std)
    for label, (params, _) in fits.items():
        for k in range(0, len(params), 2):
            vector(f"{label}_w{k//2}", params[k])
            vector(f"{label}_b{k//2}", params[k+1])
    parts.append("""inline float score(const std::array<float,24>& features, bool neural) {
    float x[24];
    for (int i = 0; i < 24; ++i) x[i] = std::clamp((features[i]-mean[i])/scale[i], -8.f, 8.f);
    if (!neural) {
        float y = linear_b0[0];
        for (int i = 0; i < 24; ++i) y += x[i] * linear_w0[i];
        return y;
    }
    float h[32], z[32];
    for (int j = 0; j < 32; ++j) {
        float sum = mlp_b0[j];
        for (int i = 0; i < 24; ++i) sum += x[i] * mlp_w0[32*i+j];
        h[j] = std::max(0.f, sum);
    }
    float y = mlp_b2[0];
    for (int j = 0; j < 32; ++j) {
        float sum = mlp_b1[j];
        for (int i = 0; i < 32; ++i) sum += h[i] * mlp_w1[32*i+j];
        z[j] = std::max(0.f, sum);
        y += z[j] * mlp_w2[j];
    }
    return y;
}
}  // namespace route_weights""")
    (ROOT / "weights.hpp").write_bytes(("\n".join(parts) + "\n").encode("ascii"))


def main():
    subsets = dataset()
    raw = subsets["train"]
    all_x = np.concatenate([x for x, _ in raw])
    mean, std = all_x.mean(axis=0), all_x.std(axis=0)
    std[std < 1.e-5] = 1
    scale = max(float(np.std(np.concatenate([y - y.mean() for _, y in raw]))), 1.e-5)
    normalized = {k: [(np.clip((x-mean)/std, -8, 8), y) for x, y in groups]
                  for k, groups in subsets.items()}
    fits, report = {}, {"data_sha256": hashlib.sha256(DATA.read_bytes()).hexdigest()}
    for label, widths in [("linear", [24, 1]), ("mlp", [24, 32, 32, 1])]:
        params, epoch = train(normalized["train"], normalized["valid"], widths, scale)
        fits[label] = (params, epoch)
        report[label] = {"epoch": epoch, **{k: evaluate(groups, lambda x: forward(x, params)[0][:, 0])
                                            for k, groups in normalized.items()}}
    export(mean, std, fits)
    report["golden"] = []
    for x, _ in subsets["test"][:8]:
        row = x[0]
        vec = np.clip((row - mean)/std, -8, 8)
        report["golden"].append({"features": row.tolist(), **{
            k: float(forward(vec[None, :], params)[0][0, 0]) for k, (params, _) in fits.items()}})
    (ROOT / "training.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf8")
    print(json.dumps({k: report[k] for k in fits}))


if __name__ == "__main__":
    main()
