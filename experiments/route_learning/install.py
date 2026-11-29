"""Package each experimental model as a standalone player-kit bot."""
import argparse
from pathlib import Path

HERE = Path(__file__).resolve().parent
BOTS = HERE.parents[2]
MODELS = {"route_hand": 0, "route_linear": 1, "route_mlp": 2, "route_tactical": 3}


def install(name):
    mode = MODELS[name]
    template = (HERE / "strategy.hpp").read_text(encoding="utf8").replace("#pragma once", "")
    for header, needed in [("planner.hpp", True), ("weights.hpp", mode in (1, 2)),
                           ("tactical.hpp", mode == 3)]:
        body = (HERE / header).read_text(encoding="utf8").replace("#pragma once", "") if needed else ""
        template = template.replace(f'#include "{header}"', body)
    destination = BOTS / name
    destination.mkdir(exist_ok=True)
    (destination / "strategy.hpp").write_bytes(
        (f"#pragma once\n#define ROUTE_MODEL {mode}\n" + template).encode("utf8"))
    for filename in ["bot.json", "CMakeLists.txt"]:
        (destination / filename).write_bytes((HERE.parents[1] / filename).read_bytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("models", nargs="*", help="subset of the four models")
    for model in parser.parse_args().models or MODELS:
        if model not in MODELS:
            parser.error(f"Unknown model: {model}")
        install(model)
