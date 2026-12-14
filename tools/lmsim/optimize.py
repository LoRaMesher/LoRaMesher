#!/usr/bin/env python3
"""Multi-objective search over protocol settings with lmsim and Optuna.

Each trial picks values for the parameters of a search space, runs lmsim on
every scenario and seed in parallel processes, reduces the result lines to
objective values (minimised or maximised) and to hard constraints (feasible
when met), and reports the Pareto front of the feasible trials.

Example:
    python tools/lmsim/optimize.py tools/lmsim/scenarios/line10.json \
        --space tools/lmsim/spaces/loramesh_basic.json \
        --seeds 1 2 3 --trials 40 --jobs 12

See tools/lmsim/README.md for the metric paths, the space file format and
the defaults.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import math
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

try:
    import optuna
except ImportError:  # pragma: no cover - message for a missing dependency
    sys.exit("optimize.py needs Optuna: pip install -r tools/lmsim/requirements.txt")

REPO = Path(__file__).resolve().parents[2]
SIM_SH = REPO / "scripts" / "sim.sh"

DEFAULT_OBJECTIVES = [
    # Energy proxy until the channel model reports energy: busiest node's airtime
    "tx.airtime_ms_node_max:min",
    # E4: network upkeep traffic
    "tx.control_airtime_ms_per_node_hour:min",
]
DEFAULT_CONSTRAINTS = [
    "classes.alarm.pdr>=0.99",
    "classes.telemetry.pdr>=0.95",
    "tx.duty_cycle_1h_node_max<=0.01",
]

CONSTRAINT_RE = re.compile(r"^\s*([A-Za-z0-9_.*]+)\s*(<=|>=)\s*([-+0-9.eE]+)\s*$")
OBJECTIVE_RE = re.compile(r"^\s*([A-Za-z0-9_.*]+)\s*:\s*(min|max)\s*$")

NATIVE_CONSTRAINTS = hasattr(optuna.trial.Trial, "set_constraint")

# A failed run or a missing metric is reported as this violation
FAILED_VIOLATION = 1e9


def metric(result: dict, path: str) -> float | None:
    """Value at a dotted path; lists are reduced to their largest element.

    Returns None when the path is missing or the value is null.
    """
    values = [result]
    for part in path.split("."):
        nxt = []
        for v in values:
            if isinstance(v, list):
                v_items = v
            else:
                v_items = [v]
            for item in v_items:
                if isinstance(item, dict) and part in item:
                    nxt.append(item[part])
        values = nxt
    flat = []
    for v in values:
        flat.extend(v if isinstance(v, list) else [v])
    numbers = [float(v) for v in flat if isinstance(v, (int, float)) and not isinstance(v, bool)]
    if not numbers or len(numbers) != len(flat):
        return None
    return max(numbers)


def parse_space(path: Path | None) -> dict:
    if path is None:
        return {}
    space = json.loads(path.read_text())
    for name, spec in space.items():
        kind = spec.get("type")
        if kind not in ("int", "float", "categorical"):
            sys.exit(f"{path}: {name}: type must be int, float or categorical")
    return space


def suggest(trial: optuna.Trial, space: dict) -> dict:
    params = {}
    for name, spec in space.items():
        kind = spec["type"]
        if kind == "int":
            params[name] = trial.suggest_int(
                name, spec["low"], spec["high"], step=spec.get("step", 1), log=spec.get("log", False)
            )
        elif kind == "float":
            params[name] = trial.suggest_float(
                name, spec["low"], spec["high"], step=spec.get("step"), log=spec.get("log", False)
            )
        else:
            params[name] = trial.suggest_categorical(name, spec["choices"])
    return params


def find_lmsim(build: bool) -> str:
    if os.environ.get("LMSIM"):
        return os.environ["LMSIM"]
    if build:
        subprocess.run(["bash", str(SIM_SH), "build", "lmsim"], check=True, stdout=subprocess.DEVNULL)
    out = subprocess.run(["bash", str(SIM_SH), "_lmsim_path"], check=True, capture_output=True, text=True)
    return out.stdout.strip()


class Runner:
    """Runs lmsim processes, at most `jobs` at a time."""

    def __init__(self, lmsim: str, jobs: int, timeout_s: float, log_dir: Path | None):
        self.lmsim = lmsim
        self.slots = threading.Semaphore(jobs)
        self.timeout_s = timeout_s
        self.log_dir = log_dir
        self.runs = 0
        self.wall_s = 0.0
        self.lock = threading.Lock()

    def run(self, scenario: Path, seed: int, params: dict, tag: str) -> dict | None:
        cmd = [self.lmsim, str(scenario), "--seed", str(seed)]
        for name, value in params.items():
            cmd += ["--set", f"{name}={json.dumps(value)}"]
        with self.slots:
            start = time.monotonic()
            try:
                proc = subprocess.run(cmd, capture_output=True, text=True, timeout=self.timeout_s)
            except subprocess.TimeoutExpired:
                print(f"[{tag}] {scenario.name} seed {seed}: timeout", file=sys.stderr)
                return None
            elapsed = time.monotonic() - start
        with self.lock:
            self.runs += 1
            self.wall_s += elapsed
        if self.log_dir is not None:
            (self.log_dir / f"{tag}_{scenario.stem}_s{seed}.err").write_text(proc.stderr)
        lines = [l for l in proc.stdout.splitlines() if l.startswith("{")]
        if proc.returncode != 0 or not lines:
            print(
                f"[{tag}] {scenario.name} seed {seed}: lmsim exit {proc.returncode}: "
                f"{proc.stderr.strip().splitlines()[-1:] or ''}",
                file=sys.stderr,
            )
            return None
        return json.loads(lines[-1])


def reduce(values: list[float | None], how: str) -> float | None:
    if any(v is None for v in values) or not values:
        return None
    if how == "mean":
        return sum(values) / len(values)
    if how == "max":
        return max(values)
    return min(values)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scenarios", nargs="+", type=Path, help="scenario JSON files")
    ap.add_argument("--space", type=Path, help="search space JSON (see README)")
    ap.add_argument("--seeds", type=int, nargs="+", default=[1, 2, 3], help="seeds per scenario")
    ap.add_argument("--trials", type=int, default=20)
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 1, help="parallel lmsim processes")
    ap.add_argument("--objective", action="append", help="PATH:min|max (repeatable)")
    ap.add_argument("--constraint", action="append", help="PATH>=X or PATH<=X (repeatable)")
    ap.add_argument(
        "--objective-reduce", choices=["mean", "max", "min"], default="mean",
        help="how objective values combine over scenarios and seeds",
    )
    ap.add_argument("--sampler", choices=["nsga2", "tpe"], default="nsga2")
    ap.add_argument("--sampler-seed", type=int, default=0)
    ap.add_argument("--storage", help="Optuna storage URL, e.g. sqlite:///lmsim.db")
    ap.add_argument("--study-name", default="lmsim")
    ap.add_argument("--timeout", type=float, default=1800.0, help="seconds per lmsim run")
    ap.add_argument("--out", type=Path, help="write one JSON line per trial here")
    ap.add_argument("--log-dir", type=Path, help="keep each run's stderr here")
    ap.add_argument("--no-build", action="store_true", help="do not build lmsim first")
    args = ap.parse_args()

    objectives = []
    for text in args.objective or DEFAULT_OBJECTIVES:
        m = OBJECTIVE_RE.match(text)
        if not m:
            ap.error(f"bad objective {text!r}; expected PATH:min or PATH:max")
        objectives.append((m.group(1), m.group(2)))
    constraints = []
    for text in args.constraint if args.constraint is not None else DEFAULT_CONSTRAINTS:
        m = CONSTRAINT_RE.match(text)
        if not m:
            ap.error(f"bad constraint {text!r}; expected PATH>=X or PATH<=X")
        constraints.append((m.group(1), m.group(2), float(m.group(3))))

    space = parse_space(args.space)
    lmsim = find_lmsim(build=not args.no_build)
    if args.log_dir:
        args.log_dir.mkdir(parents=True, exist_ok=True)
    runner = Runner(lmsim, args.jobs, args.timeout, args.log_dir)
    runs_per_trial = len(args.scenarios) * len(args.seeds)
    trial_jobs = max(1, args.jobs // runs_per_trial)
    out_lock = threading.Lock()

    def evaluate(trial: optuna.Trial):
        params = suggest(trial, space)
        tag = f"t{trial.number}"
        jobs = [(sc, seed) for sc in args.scenarios for seed in args.seeds]
        with concurrent.futures.ThreadPoolExecutor(max_workers=len(jobs)) as pool:
            results = list(pool.map(lambda j: runner.run(j[0], j[1], params, tag), jobs))

        # Constraints use the worst case over scenarios and seeds; c <= 0 is feasible
        violations = []
        for path, op, bound in constraints:
            values = [metric(r, path) if r else None for r in results]
            if any(v is None for v in values):
                # A class without traffic has no ratio; only failed runs count
                if all(r is not None for r in results) and all(v is None for v in values):
                    violations.append(0.0)
                else:
                    violations.append(FAILED_VIOLATION)
                continue
            worst = min(values) if op == ">=" else max(values)
            violations.append(bound - worst if op == ">=" else worst - bound)
        trial.set_user_attr("constraints", violations)
        if NATIVE_CONSTRAINTS:
            for (path, op, bound), violation in zip(constraints, violations):
                trial.set_constraint(f"{path}{op}{bound}", violation)

        values = []
        for path, direction in objectives:
            v = reduce([metric(r, path) if r else None for r in results], args.objective_reduce)
            values.append(float("nan") if v is None else v)
        trial.set_user_attr("seeds_failed", sum(r is None for r in results))

        if args.out:
            record = {
                "trial": trial.number,
                "params": params,
                "objectives": dict(zip([o[0] for o in objectives], values)),
                "violations": dict(zip([c[0] + c[1] + str(c[2]) for c in constraints], violations)),
                "feasible": all(v <= 0 for v in violations),
                "results": results,
            }
            with out_lock, args.out.open("a") as f:
                f.write(json.dumps(record, allow_nan=True) + "\n")
        print(
            f"[{tag}] {params} -> "
            + ", ".join(f"{p}={v:.4g}" for (p, _), v in zip(objectives, values))
            + ("  feasible" if all(v <= 0 for v in violations) else "  infeasible"),
            file=sys.stderr,
        )
        return tuple(values)

    def constraints_func(trial: optuna.trial.FrozenTrial):
        return trial.user_attrs.get("constraints", [FAILED_VIOLATION] * len(constraints))

    # Optuna 5 takes constraints from Trial.set_constraint(); older versions
    # from the sampler's constraints_func
    extra = {} if NATIVE_CONSTRAINTS else {"constraints_func": constraints_func}
    if args.sampler == "nsga2":
        sampler = optuna.samplers.NSGAIISampler(seed=args.sampler_seed, **extra)
    else:
        sampler = optuna.samplers.TPESampler(seed=args.sampler_seed, **extra)
    optuna.logging.set_verbosity(optuna.logging.WARNING)
    study = optuna.create_study(
        study_name=args.study_name,
        storage=args.storage,
        load_if_exists=args.storage is not None,
        sampler=sampler,
        directions=["minimize" if d == "min" else "maximize" for _, d in objectives],
    )

    start = time.monotonic()
    study.optimize(evaluate, n_trials=args.trials, n_jobs=trial_jobs)
    wall = time.monotonic() - start

    feasible = [
        t for t in study.best_trials
        if all(v <= 0 for v in t.user_attrs.get("constraints", [FAILED_VIOLATION]))
    ]
    print(f"\n{len(study.trials)} trials, {runner.runs} lmsim runs, {wall:.1f} s wall "
          f"({runner.wall_s / max(1, runner.runs):.2f} s per run)")
    print(f"Pareto front of feasible trials ({len(feasible)}):")
    names = [p for p, _ in objectives]
    for t in sorted(feasible, key=lambda t: t.values[0]):
        vals = ", ".join(f"{n}={v:.4g}" for n, v in zip(names, t.values))
        print(f"  trial {t.number}: {vals}  params={json.dumps(t.params, sort_keys=True)}")
    if not feasible:
        print("  none: no trial met every constraint")
    return 0


if __name__ == "__main__":
    sys.exit(main())
