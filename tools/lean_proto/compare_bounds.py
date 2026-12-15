#!/usr/bin/env python3
"""Sets the measured C1/C2 scenario runs next to the bounds proven in Lean.

    compare_bounds.py --raw RAW_DIR --bounds BOUNDS_JSON --out OUT_DIR
                      [--meta key=value ...]

RAW_DIR holds the files written by lean_proto_scenarios
(<scenario>_<protocol>_seed<N>.json). BOUNDS_JSON is the output of
MeshProto/C2/SimBounds.lean (constants, hypothesis checks and bounds per
scenario). OUT_DIR receives, each as {"rows": [...], "meta": {...}}:

  <scenario>_<protocol>_seed<N>_messages.json  one row per message
  <scenario>_<protocol>_seed<N>_nodes.json     one row per node
  runs.json        one row per run (delivery, latency, airtime, listening)
  bounds.json      the Lean bounds, as evaluated
  violations.json  every measured value above its proven bound (should be
                   empty: a row here is a modelling mismatch between the
                   Lean model and the simulator)

The exit status is 1 when a violation, a failed hypothesis check, a
constant that differs between C++ and Lean, or two differing runs is found.
"""

import argparse
import glob
import json
import math
import os
import re
import statistics
import sys

NC_PER_MAH = 3.6e9  # 1 mAh = 3.6 C


def ceil_div(a, b):
    return (a + b - 1) // b


def load(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def dump(path, rows, meta):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"rows": rows, "meta": meta}, f, indent=1)
        f.write("\n")


# Constants of the C++ run and the Lean evaluation that must agree
SAME_CONSTANTS = [
    ("p", "p"), ("d", "d"), ("w", "w"), ("L", "L"), ("D", "D"), ("Tb", "Tb"),
    ("Td", "Td"), ("Tf", "Tf"), ("c", "c"), ("tDisc", "tDisc"),
    ("Lambda", "Lambda"), ("H", "H"), ("horizon_slots", "horizon"),
    ("window_slots", "W"), ("slot_ms", "slot_ms"), ("delta", "Delta"),
    ("hmax", "hmax"), ("rho", "rho"), ("nodes", "M"),
]

HYPOTHESES = ["polyOk", "polyOk_listen", "c1_okK", "c2_okK", "Tb_pos",
              "c1_hlat", "c2_hlat"]


def check(violations, ok, what, **row):
    """Records a violation when ok is false."""
    if not ok:
        violations.append(dict(row, check=what))
    return ok


def message_rows(run, bound, protocol, violations, tag):
    meta = run["meta"]
    slot_s = meta["slot_ms"] / 1000.0
    by_hops = bound["c1_latency_by_hops" if protocol == "c1"
                    else "c2_latency_by_hops"]
    rows = []
    for m in run["messages"]:
        latency = m["delivered_slot"] - m["created"] if m["delivered"] else None
        path_bound = by_hops[m["hops"]]
        row = dict(tag, message=m["message"], kind=m["kind"], src=m["src"],
                   dst=m["dst"], hops=m["hops"], created_slot=m["created"],
                   delivered=m["delivered"],
                   delivered_slot=m["delivered_slot"] if m["delivered"] else None,
                   deliveries=m["deliveries"], misdeliveries=m["misdeliveries"],
                   latency_slots=latency,
                   latency_s=None if latency is None else round(latency * slot_s, 3),
                   bound_path_slots=path_bound,
                   bound_path_s=round(path_bound * slot_s, 3),
                   bound_deadline_slots=bound["D"],
                   bound_deadline_s=round(bound["D"] * slot_s, 3))
        if latency is not None:
            row["latency_over_bound"] = round(latency / path_bound, 6)
            row["within_path_bound"] = check(
                violations, latency <= path_bound, "latency <= path bound "
                "(induction of timely: tDisc + n(H-1) + 1 for C2, n(H-1) + 1 for C1)",
                **tag, message=m["message"], measured=latency, bound=path_bound)
            row["within_deadline"] = check(
                violations, latency <= bound["D"], "latency <= D (timely)",
                **tag, message=m["message"], measured=latency, bound=bound["D"])
        else:
            # Undelivered by the horizon: a violation only if the deadline passed
            due = m["created"] + bound["D"] < meta["horizon_slots"]
            row["within_path_bound"] = None
            row["within_deadline"] = check(
                violations, not due, "delivered by born + D (timely)", **tag,
                message=m["message"], measured=None, bound=bound["D"])
        check(violations, m["deliveries"] <= 1, "at most one delivery", **tag,
              message=m["message"], measured=m["deliveries"], bound=1)
        check(violations, m["misdeliveries"] == 0,
              "delivered only at the destination (integrity)", **tag,
              message=m["message"], measured=m["misdeliveries"], bound=0)
        rows.append(row)
    return rows


def node_rows(run, bound, protocol, violations, tag):
    meta = run["meta"]
    slot_s = meta["slot_ms"] / 1000.0
    slot_us = meta["slot_ms"] * 1000
    L, w, c = bound["L"], bound["w"], bound["c"]
    Tb, Td, W = bound["Tb"], bound["Td"], bound["W"]
    sleep_nc = bound["cost_nC_per_slot"]["sleep"]
    rows = []
    for n in run["nodes"]:
        deg = n["degree"]
        slots = n["slots"]
        row = dict(tag, node=n["node"], boot_slot=n["boot_slot"], degree=deg,
                   slots=slots, rx_slots=n["rx_slots"], tx_slots=n["tx_slots"],
                   data_tx_slots=n["data_tx_slots"],
                   beacon_tx_slots=n["beacon_tx_slots"],
                   sleep_slots=n["sleep_slots"],
                   listening_fraction=round(n["rx_slots"] / slots, 6),
                   listening_s=round(n["receive_us"] / 1e6, 3),
                   max_window_rx_slots=n["max_window_rx_slots"],
                   max_window_tx_slots=n["max_window_tx_slots"],
                   airtime_s=round(n["airtime_us"] / 1e6, 4),
                   max_hour_airtime_s=round(n["max_hour_airtime_us"] / 1e6, 4),
                   duty_cycle_violations=n["duty_cycle_violations"],
                   energy_mah=round(n["energy_mah"], 6),
                   frames_decoded=n["frames_decoded"],
                   max_tx_per_message=n["max_tx_per_message"],
                   learned_neighbours=n["learned_neighbours"],
                   learned_non_neighbours=n["learned_non_neighbours"])
        nid = dict(tag, node=n["node"])
        # The accounting and the slot model agree on listening time
        check(violations, n["receive_us"] == n["rx_slots"] * slot_us,
              "RX time of the channel accounting = RX slots x slot length",
              **nid, measured=n["receive_us"], bound=n["rx_slots"] * slot_us)
        check(violations, n["extra_frames"] == 0, "one frame per slot", **nid,
              measured=n["extra_frames"], bound=0)
        check(violations, n["learned_non_neighbours"] == 0,
              "learned only real neighbours (table_sound)", **nid,
              measured=n["learned_non_neighbours"], bound=0)
        # U6 amplification and U1 airtime
        check(violations, n["max_tx_per_message"] <= w,
              "transmissions per message <= w (amplification)", **nid,
              measured=n["max_tx_per_message"], bound=w)
        air = bound["air_slots_per_window"]
        row["bound_window_tx_slots"] = air
        check(violations, n["max_window_tx_slots"] <= air,
              "transmit slots per window <= ceil(W/L) w (airtime)", **nid,
              measured=n["max_window_tx_slots"], bound=air)
        # An hour of time meets at most W + 1 slots, each frame is shorter
        # than a slot
        air_hour = ceil_div(W + 1, L) * w
        row["bound_hour_airtime_s"] = round(air_hour * slot_s, 3)
        check(violations, n["max_hour_airtime_us"] <= air_hour * slot_us,
              "airtime per hour <= ceil((W+1)/L) w slots", **nid,
              measured=n["max_hour_airtime_us"], bound=air_hour * slot_us)
        check(violations, n["duty_cycle_violations"] == 0,
              "no duty-cycle violation (U1)", **nid,
              measured=n["duty_cycle_violations"], bound=0)

        if protocol == "c2":
            # listen_window, for this node over its life: the decoded senders
            # are its neighbours
            life = deg * min(c, w) * ceil_div(slots, L) + (Tb + L) * ceil_div(slots, Td)
            window = bound["c2_listenW_by_n"][deg]
            row["bound_listen_slots"] = life
            row["bound_listen_s"] = round(life * slot_s, 3)
            row["bound_window_rx_slots"] = window
            row["listen_over_bound"] = round(n["rx_slots"] / life, 6)
            check(violations, n["rx_slots"] <= life,
                  "RX slots <= n min(c,w) ceil(T/L) + (Tb+L) ceil(T/Td) (listen_window)",
                  **nid, measured=n["rx_slots"], bound=life)
            check(violations, n["max_window_rx_slots"] <= window,
                  "RX slots per window <= listenW (listen_win)", **nid,
                  measured=n["max_window_rx_slots"], bound=window)
            check(violations, n["rx_slots"] <= bound["c2_listen_life_by_n"][deg],
                  "RX slots <= ceil(T/W) listenW (listen_life)", **nid,
                  measured=n["rx_slots"], bound=bound["c2_listen_life_by_n"][deg])
            energy_nc = bound["c2_energy_nC_by_n"][deg]
        else:
            # C1 listens in every slot it does not transmit in
            lower = max(0, slots - ceil_div(slots, L) * w)
            row["bound_listen_slots"] = slots
            row["bound_listen_s"] = round(slots * slot_s, 3)
            row["bound_window_rx_slots"] = W
            row["lower_bound_listen_slots"] = lower
            row["listen_over_bound"] = round(n["rx_slots"] / slots, 6)
            check(violations, n["rx_slots"] <= slots, "RX slots <= slots", **nid,
                  measured=n["rx_slots"], bound=slots)
            check(violations, n["rx_slots"] >= lower,
                  "RX slots >= T - ceil(T/L) w (C1run.listen_lower)", **nid,
                  measured=n["rx_slots"], bound=lower)
            check(violations, n["sleep_slots"] == 0, "C1 never sleeps", **nid,
                  measured=n["sleep_slots"], bound=0)
            energy_nc = bound["c1_energy_nC"]
        # energyBound over the horizon; the accounting also covers one slot
        # before global slot 0, in which every node sleeps
        energy_bound = (energy_nc + sleep_nc) / NC_PER_MAH
        row["bound_energy_mah"] = round(energy_bound, 6)
        row["energy_over_bound"] = round(n["energy_mah"] / energy_bound, 6)
        check(violations, n["energy_mah"] <= energy_bound,
              "energy <= energyBound (energy_le)", **nid,
              measured=n["energy_mah"], bound=energy_bound)
        rows.append(row)
    return rows


def summary_row(run, messages, nodes, tag, bound):
    meta = run["meta"]
    slot_s = meta["slot_ms"] / 1000.0
    lat = [m["latency_slots"] for m in messages if m["latency_slots"] is not None]
    by_kind = {}
    for kind in ("telemetry", "alarm"):
        ks = [m["latency_slots"] for m in messages
              if m["kind"] == kind and m["latency_slots"] is not None]
        by_kind[kind] = ks
    rx = [n["rx_slots"] for n in nodes]
    frac = [n["listening_fraction"] for n in nodes]
    energy = [n["energy_mah"] for n in nodes]
    row = dict(tag,
               runs_identical=meta["runs_identical"],
               wall_seconds_per_run=round(meta["wall_seconds_per_run"], 1),
               generated=len(messages),
               delivered=len(lat),
               delivery_ratio=round(len(lat) / len(messages), 6),
               latency_max_slots=max(lat) if lat else None,
               latency_mean_slots=round(statistics.mean(lat), 1) if lat else None,
               latency_median_slots=statistics.median(lat) if lat else None,
               latency_max_s=round(max(lat) * slot_s, 2) if lat else None,
               latency_mean_s=round(statistics.mean(lat) * slot_s, 2) if lat else None,
               telemetry_latency_max_s=round(max(by_kind["telemetry"]) * slot_s, 2)
               if by_kind["telemetry"] else None,
               alarm_latency_max_s=round(max(by_kind["alarm"]) * slot_s, 2)
               if by_kind["alarm"] else None,
               latency_over_bound_max=max((m["latency_over_bound"] for m in messages
                                           if "latency_over_bound" in m), default=None),
               deadline_D_slots=bound["D"],
               deadline_D_s=round(bound["D"] * slot_s, 1),
               max_hour_airtime_s=max(n["max_hour_airtime_s"] for n in nodes),
               bound_hour_airtime_s=nodes[0]["bound_hour_airtime_s"],
               duty_cycle_violations=sum(n["duty_cycle_violations"] for n in nodes),
               listening_fraction_min=min(frac),
               listening_fraction_mean=round(statistics.mean(frac), 4),
               listening_fraction_max=max(frac),
               listening_s_max=max(n["listening_s"] for n in nodes),
               listen_over_bound_max=max(n["listen_over_bound"] for n in nodes),
               energy_mah_mean=round(statistics.mean(energy), 4),
               energy_mah_max=round(max(energy), 4),
               energy_over_bound_max=max(n["energy_over_bound"] for n in nodes),
               frames=meta["frames"],
               learn_events=meta["learn_events"],
               losses=meta["losses"])
    return row


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--raw", required=True)
    parser.add_argument("--bounds", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--meta", action="append", default=[],
                        help="key=value added to every meta")
    args = parser.parse_args()

    extra = dict(kv.split("=", 1) for kv in args.meta)
    lean = load(args.bounds)
    bounds = {row["scenario"]: row for row in lean["rows"]}
    os.makedirs(args.out, exist_ok=True)

    problems = []
    violations = []
    for name, row in bounds.items():
        for h in HYPOTHESES:
            if row[h] is not True:
                problems.append(f"{name}: hypothesis {h} is false")

    runs = []
    files = sorted(glob.glob(os.path.join(args.raw, "*_seed*.json")))
    for path in files:
        match = re.match(r"(.+)_(c[12])_seed(\d+)\.json$", os.path.basename(path))
        if not match:
            continue
        run = load(path)
        meta = run["meta"]
        scenario, protocol, seed = meta["scenario"], meta["protocol"], meta["seed"]
        bound = bounds[scenario]
        for ours, theirs in SAME_CONSTANTS:
            if meta[ours] != bound[theirs]:
                problems.append(f"{path}: {ours} = {meta[ours]} but Lean "
                                f"{theirs} = {bound[theirs]}")
        if not meta["runs_identical"]:
            problems.append(f"{path}: the two runs differ")
        tag = {"scenario": scenario, "protocol": protocol, "seed": seed}
        found = []
        messages = message_rows(run, bound, protocol, found, tag)
        nodes = node_rows(run, bound, protocol, found, tag)
        violations.extend(found)
        file_meta = dict(extra, scenario=scenario, protocol=protocol, seed=seed,
                         seeds=[seed], run_meta=meta, lean_bounds=bound,
                         violations=len(found))
        stem = f"{scenario}_{protocol}_seed{seed}"
        dump(os.path.join(args.out, stem + "_messages.json"), messages,
             dict(file_meta, rows="one per message; latency in slots of "
                  f"{meta['slot_ms']} ms after creation"))
        dump(os.path.join(args.out, stem + "_nodes.json"), nodes,
             dict(file_meta, rows="one per node; slots from boot to the horizon"))
        runs.append(summary_row(run, messages, nodes, tag, bound)
                    | {"violations": len(found)})

    seeds = sorted({r["seed"] for r in runs})
    common = dict(extra, scenarios=sorted(bounds), seeds=seeds)
    dump(os.path.join(args.out, "runs.json"), runs,
         dict(common, rows="one per run (scenario, protocol, seed)"))
    dump(os.path.join(args.out, "bounds.json"), lean["rows"],
         dict(common, **lean["meta"]))
    dump(os.path.join(args.out, "violations.json"), violations + [
        {"check": p} for p in problems],
         dict(common, rows="measured values above their proven bounds, failed "
              "hypotheses and C++/Lean constant mismatches; empty when the "
              "simulator stays within every bound"))

    print(f"{len(runs)} runs, {len(violations)} bound violations, "
          f"{len(problems)} other problems")
    if violations or problems:
        print("=" * 72)
        print("!!! MODELLING MISMATCH: measured values exceed proven bounds !!!")
        for v in (violations + [{"check": p} for p in problems])[:50]:
            print("  ", json.dumps(v))
        print("=" * 72)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
