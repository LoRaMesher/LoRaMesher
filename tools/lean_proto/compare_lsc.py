#!/usr/bin/env python3
"""Sets the measured LSC scenario runs next to the bounds proven in Lean.

    compare_lsc.py --raw RAW_DIR --bounds BOUNDS_JSON --out OUT_DIR
                   [--meta key=value ...]

RAW_DIR holds the files written by lean_proto_lsc
(<scenario>_lsc_seed<N>.json). BOUNDS_JSON is the output of
MeshProto/LSC/SimBounds.lean (constants, hypothesis checks and bounds per
scenario). OUT_DIR receives, each as {"rows": [...], "meta": {...}}:

  <scenario>_lsc_seed<N>_messages.json  one row per message
  <scenario>_lsc_seed<N>_hops.json      one row per (message, sending node)
  <scenario>_lsc_seed<N>_nodes.json     one row per node
  runs.json        one row per run (agreement, latency, delivery, airtime,
                   energy, the hypotheses of the scenario)
  hypotheses.json  one row per run: every hypothesis of LSC.universal and
                   LSC.universal_tele (the class Class3), checked on the scenario
  bounds.json      the Lean bounds, as evaluated
  violations_inside.json   measured values above their proven bounds in
                   scenarios that meet every hypothesis (should be empty: a
                   row here is a modelling mismatch between Lean and the
                   simulator)
  violations_outside.json  the same checks in scenarios outside the
                   hypotheses (expected: the theorems promise nothing there)

The exit status is 1 when a violation inside the hypotheses, a failed
hypothesis check of an inside scenario, a constant that differs between C++
and Lean, or two differing runs is found.
"""

import argparse
import glob
import json
import math
import os
import re
import statistics
import sys
from collections import defaultdict, deque

NC_PER_MAH = 3.6e9  # 1 mAh = 3.6 C


def load(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def dump(path, rows, meta):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"rows": rows, "meta": meta}, f, indent=1)
        f.write("\n")


# Constants of the C++ run and the Lean evaluation that must agree
SAME_CONSTANTS = [
    ("nodes", "M"), ("delta", "Delta"), ("delta_i", "Delta_I"), ("hmax", "hmax"),
    ("sink", "sink"), ("c1", "c1"), ("q", "q"), ("p", "p"), ("g", "g"), ("d", "d"), ("w", "w"), ("L", "L"),
    ("S", "S"), ("Tsw", "Tsw"), ("Tfz", "Tfz"), ("Tb", "Tb"), ("Tf", "Tf"),
    ("Tskew", "Tskew"), ("chunk", "chunk"), ("Da", "Da"), ("Dt", "Dt"),
    ("dst_bits", "dst_bits"), ("src_bits", "src_bits"),
    ("seq_bits", "seq_bits"), ("age_bits", "age_bits"),
    ("sender_bits", "sender_bits"), ("phase_bits", "phase_bits"),
    ("lambda_a", "Lambda_a"), ("lambda_t", "Lambda_t"),
    ("lambda_at", "Lambda_aT"), ("rho_a", "rho_a"), ("rho_t", "rho_t"),
    ("horizon_slots", "horizon"), ("window_slots", "W"), ("slot_ms", "slot_ms"),
]


def db_to_mw(db):
    return 10 ** (db / 10)


def mw_to_db(mw):
    return 10 * math.log10(mw)


def most_in_window(slots, window):
    slots = sorted(slots)
    best, first = 0, 0
    for i, s in enumerate(slots):
        while s >= slots[first] + window:
            first += 1
        best = max(best, i - first + 1)
    return best


def first_free(S, bad):
    for x in range(S):
        if x not in bad:
            return x
    return 0


def greedy_colouring(n, near, boots, S):
    """LS.gcol on the three-hop relation (LSC.netOf3): in ID order, the first
    residue (own clock) not used by a smaller ID within three hops; returned
    as global residues."""
    col = {}
    for v in range(n):
        bad = {(col[u] - boots[v]) % S for u in range(v) if near[v][u]}
        col[v] = (boots[v] + first_free(S, bad)) % S
    return [col[v] for v in range(n)]


class Checker:
    def __init__(self, tag, inside):
        self.tag = tag
        self.inside = inside
        self.found = []

    def check(self, ok, what, **row):
        if not ok:
            self.found.append(dict(self.tag, check=what, inside_hypotheses=self.inside,
                                   **row))
        return ok


def analyse(run, bound):
    meta = run["meta"]
    n = meta["nodes"]
    S, L = bound["S"], bound["L"]
    slot_s = meta["slot_ms"] / 1000.0
    slot_us = meta["slot_ms"] * 1000
    horizon = meta["horizon_slots"]
    boots = meta["boot_slots"]
    sink = meta["sink"]
    Da, Dt = bound["Da"], bound["Dt"]
    tag = {"scenario": meta["scenario"], "protocol": "lsc", "seed": meta["seed"]}

    adj = [[False] * n for _ in range(n)]
    for a, b in meta["links"]:
        adj[a][b] = adj[b][a] = True
    weak = [[False] * n for _ in range(n)]
    for a, b in meta["weak_links"]:
        weak[a][b] = weak[b][a] = True
    nbrs = [[u for u in range(n) if adj[v][u]] for v in range(n)]
    # Within two decode hops, and within three (LSC.netOf3, LSC.ofAdj3)
    near2 = [[u != v and (adj[v][u] or any(adj[v][x] and adj[x][u] for x in range(n)))
              for u in range(n)] for v in range(n)]
    near = [[u != v and (near2[v][u] or any(near2[v][x] and adj[x][u] for x in range(n)))
             for u in range(n)] for v in range(n)]

    def hops_to(dst):
        h = [None] * n
        h[dst] = 0
        q = deque([dst])
        while q:
            v = q.popleft()
            for u in nbrs[v]:
                if h[u] is None:
                    h[u] = h[v] + 1
                    q.append(u)
        return h

    T1 = max(boots)
    agree = T1 + bound["Tsw"]

    # ---- Hypotheses of LSC.universal / universal_tele (Class3) on this scenario ----
    hyp = {}
    hyp["lean_checks"] = bool(bound["all_checks"])
    hyp["symmetric_links"] = all(adj[a][b] == adj[b][a] for a in range(n) for b in range(n))
    hyp["no_self_hearing"] = not any(adj[v][v] for v in range(n))
    hyp["degree_le_Delta"] = max(len(x) for x in nbrs) <= bound["Delta"]
    hyp["boot_skew_le_Tskew"] = max(boots) - min(boots) <= bound["Tskew"]
    hyp["stable_links"] = True  # static topology, every node registered from slot 0
    # The interferers of a receiver r (MeshSpec's `interferes`): the nodes
    # whose transmission alone destroys a frame of a link at r. A link does
    # (two links tie, below the capture threshold); a weak pair does when it
    # is within the capture threshold of a link (a hidden interferer: below
    # the SF sensitivity, so never decoded). The model is pairwise, so the
    # weak pairs that are NOT interferers must not destroy a frame together
    # either (their summed power stays below the link by the threshold).
    link, weak_snr = meta["link_snr_db"], meta["weak_snr_db"]
    capture, sens = meta["capture_threshold_db"], meta["snr_threshold_db"]
    weak_interferes = link - weak_snr < capture
    interferers = [[x for x in range(n) if adj[r][x] or (weak[r][x] and weak_interferes)]
                   for r in range(n)]
    hidden = [[x for x in interferers[r] if not adj[r][x]] for r in range(n)]
    worst_margin = None
    for r in range(n):
        harmless = [x for x in range(n) if weak[r][x] and not weak_interferes]
        if harmless:
            margin = link - mw_to_db(sum(db_to_mw(weak_snr) for _ in harmless))
            worst_margin = margin if worst_margin is None else min(worst_margin, margin)
    hyp["weak_pairs_undecodable"] = weak_snr < sens
    hyp["pairwise_interference"] = worst_margin is None or worst_margin >= capture
    hyp["worst_capture_margin_db"] = None if worst_margin is None else round(worst_margin, 2)
    hyp["hidden_interferer_pairs"] = sum(len(h) for h in hidden) // 2
    hyp["no_hidden_interferer"] = not any(hidden)  # NOT required by LSC
    hyp["max_interferers"] = max(len(i) for i in interferers)
    hyp["interferers_le_Delta_I"] = hyp["max_interferers"] <= bound["Delta_I"]
    within = [(r, x) for r in range(n) for x in interferers[r] if not near2[r][x]]
    hyp["within2_violations"] = within
    hyp["interferers_within_two_hops"] = not within
    ball = max(sum(1 for u in range(n) if near[v][u]) for v in range(n))
    hyp["ball3_max"] = ball
    hyp["ball3_lt_S"] = ball < S

    msgs = run["messages"]
    alarms = [m for m in msgs if m["kind"] == "alarm"]
    teles = [m for m in msgs if m["kind"] == "telemetry"]
    loads = {
        "Lambda_a": most_in_window([m["created"] for m in alarms], Da + 1),
        "Lambda_t": most_in_window([m["created"] for m in teles], Dt + 1),
        "Lambda_aT": most_in_window([m["created"] for m in alarms], Da + Dt + 1),
        "rho_a": max([most_in_window([m["created"] for m in alarms if m["src"] == v], Da + 1)
                      for v in range(n)]),
        "rho_t": max([most_in_window([m["created"] for m in teles if m["src"] == v], Dt + 1)
                      for v in range(n)]),
    }
    hyp["netload_alarm"] = loads["Lambda_a"] <= bound["Lambda_a"]
    hyp["netload_telemetry"] = loads["Lambda_t"] <= bound["Lambda_t"]
    hyp["netload_alarm_over_Dt"] = loads["Lambda_aT"] <= bound["Lambda_aT"]
    hyp["load_per_source"] = (loads["rho_a"] <= bound["rho_a"] and
                              loads["rho_t"] <= bound["rho_t"])
    hyp["flows_after_agreement"] = all(m["created"] >= agree for m in msgs)
    hyp["flows_dst_ne_src"] = all(m["dst"] != m["src"] for m in msgs)
    hyp["class_convention"] = all(
        ((m["created"] - boots[m["src"]]) % 2 == 0) == (m["kind"] == "alarm") and
        m["requested"] <= m["created"] <= m["requested"] + 1 for m in msgs)
    hyp["frames_conform"] = meta["nonconforming_frames"] == 0
    required = ["lean_checks", "symmetric_links", "no_self_hearing", "degree_le_Delta",
                "boot_skew_le_Tskew", "stable_links", "weak_pairs_undecodable",
                "pairwise_interference", "interferers_le_Delta_I",
                "interferers_within_two_hops", "ball3_lt_S", "netload_alarm",
                "netload_telemetry", "netload_alarm_over_Dt", "load_per_source",
                "flows_after_agreement", "flows_dst_ne_src", "class_convention",
                "frames_conform"]
    inside = all(hyp[k] for k in required)
    hyp["failed"] = [k for k in required if not hyp[k]]
    hyp["inside_hypotheses"] = inside
    hyp["declared_inside"] = meta["inside_hypotheses"]
    hyp["measured_loads"] = loads
    hyp["T1"] = T1
    chk = Checker(tag, inside)

    # ---- Agreement ----
    tx = run["tx"]  # [slot, node, msg, age, phase, seq, entries]
    final = {}
    freeze_slot = {}
    for slot, v, res in run["freezes"]:
        final[v] = (res + boots[v]) % S
        freeze_slot[v] = slot
    gcol = greedy_colouring(n, near, boots, S)
    last_other = defaultdict(lambda: None)
    for slot, v, m, age, phase, seq, ne in tx:
        g = (phase % S + boots[v]) % S
        if v in final and g != final[v]:
            last_other[v] = slot
    conv = {v: (last_other[v] + 1 if last_other[v] is not None else boots[v]) for v in range(n)}
    converged = max(conv.values())
    conflicts = [(a, b) for a in range(n) for b in range(a + 1, n)
                 if near[a][b] and final.get(a) == final.get(b)]
    # A sender s to a receiver r and another interferer x of r in one class:
    # their frames collide at r (what LSP's two-hop colouring allowed)
    interferer_conflicts = sorted({(r, s, x) for r in range(n) for s in nbrs[r]
                                   for x in interferers[r]
                                   if x != s and final.get(s) is not None and
                                   final.get(s) == final.get(x)})
    agreement = {
        "T1": T1,
        "frozen_all": len(final) == n,
        "freeze_at_boot_plus_Tfz": all(freeze_slot.get(v) == boots[v] + bound["Tfz"]
                                       for v in range(n)),
        "converged_slot": converged,
        "converged_after_T1_slots": converged - T1,
        "converged_after_T1_s": round((converged - T1) * slot_s, 1),
        "bound_converge_after_T1_slots": bound["converge_after_T1"],
        "agreement_slot": agree,
        "agreement_after_T1_slots": bound["Tsw"],
        "agreement_after_T1_s": round(bound["Tsw"] * slot_s, 1),
        "agreement_after_last_boot_s": round(bound["Tsw"] * slot_s, 1),
        "frozen_equals_greedy": all(final.get(v) == gcol[v] for v in range(n)),
        "distance3_conflicts": len(conflicts),
        "interferer_class_conflicts": interferer_conflicts,
        "global_residues": [final.get(v) for v in range(n)],
        "greedy_residues": gcol,
    }
    chk.check(agreement["frozen_all"], "every node froze a residue", measured=len(final), bound=n)
    chk.check(converged - T1 <= bound["converge_after_T1"],
              "slots announced from G0 + N Rnd on are the greedy ones (LSC.converge)",
              measured=converged - T1, bound=bound["converge_after_T1"])
    chk.check(agreement["frozen_equals_greedy"],
              "frozen slot classes = greedy distance-3 colouring (LSC.freeze_agrees)",
              measured=agreement["global_residues"], bound=gcol)
    chk.check(not conflicts, "distinct slot classes within three hops (LSC.agreement3)",
              measured=conflicts, bound=[])
    chk.check(not interferer_conflicts, "a sender and every other interferer of its "
              "receiver in distinct classes (LSC.slot_classes3)",
              measured=interferer_conflicts, bound=[])

    # Data frames lost at a listening neighbour after agreement
    tx_at = defaultdict(set)
    for slot, v, m, age, phase, seq, ne in tx:
        tx_at[slot].add(v)
    got = set((slot, v, m) for slot, v, m in run["rx"])
    missed = 0
    for slot, v, m, age, phase, seq, ne in tx:
        if m < 0 or slot < agree:
            continue
        for r in nbrs[v]:
            if r not in tx_at[slot] and (slot, r, m) not in got:
                missed += 1
    agreement["data_frames_lost_after_agreement"] = missed
    chk.check(missed == 0, "no data frame lost at a neighbour after T1 + Tsw "
              "(collision freedom with hidden interferers, LSC.collision_free3)", measured=missed, bound=0)

    # ---- Messages and hops ----
    first_rx = {}
    for slot, v, m in run["rx"]:
        first_rx.setdefault((v, m), slot)
    sent = defaultdict(list)
    for slot, v, m, age, phase, seq, ne in tx:
        if m >= 0:
            sent[(v, m)].append((slot, seq))
    msg_rows, hop_rows = [], []
    for m in msgs:
        alarm = m["kind"] == "alarm"
        D = Da if alarm else Dt
        by_hops = bound["alarm_path_by_hops" if alarm else "telemetry_path_by_hops"]
        wait_bound = bound["wait_alarm" if alarm else "wait_telemetry"]
        hop_bound = bound["hop_alarm" if alarm else "hop_telemetry"]
        born = m["created"]
        h = m["hops"]
        covered = born >= agree and h <= bound["hmax"]
        lat = m["delivered_slot"] - born if m["delivered"] else None
        path_bound = by_hops[h] if h < len(by_hops) else None
        row = dict(tag, message=m["message"], kind=m["kind"], src=m["src"], dst=m["dst"],
                   hops=h, requested_slot=m["requested"], created_slot=born,
                   covered_by_theorem=covered, delivered=m["delivered"],
                   delivered_slot=m["delivered_slot"] if m["delivered"] else None,
                   deliveries=m["deliveries"], misdeliveries=m["misdeliveries"],
                   latency_slots=lat,
                   latency_s=None if lat is None else round(lat * slot_s, 3),
                   latency_from_request_s=None if lat is None else
                   round((m["delivered_slot"] - m["requested"]) * slot_s, 3),
                   bound_path_slots=path_bound,
                   bound_path_s=None if path_bound is None else round(path_bound * slot_s, 3),
                   bound_deadline_slots=D, bound_deadline_s=round(D * slot_s, 3))
        mid = dict(message=m["message"], kind=m["kind"])
        if lat is not None:
            if path_bound:
                row["latency_over_path_bound"] = round(lat / path_bound, 4)
            if covered:
                chk.check(lat <= path_bound, "latency <= n (per-hop bound) (induction of "
                          "timely_gen)", **mid, measured=lat, bound=path_bound)
                chk.check(lat <= D, "latency <= D (LSC.universal / universal_tele)",
                          **mid, measured=lat, bound=D)
        elif covered and born + D < horizon:
            chk.check(False, "delivered by born + D (LSC.universal / universal_tele)",
                      **mid, measured=None, bound=D)
        chk.check(m["deliveries"] <= 1, "at most one delivery", **mid,
                  measured=m["deliveries"], bound=1)
        chk.check(m["misdeliveries"] == 0, "delivered only at the destination (U3)",
                  **mid, measured=m["misdeliveries"], bound=0)
        # Per hop: from the slot a node holds the message (its creation at the
        # source, one slot after its first decode at a relay) to its send
        holders = {m["src"]: born}
        for (v, mm), slot in first_rx.items():
            if mm == m["message"] and v != m["src"]:
                holders[v] = slot + 1
        waits = []
        for v, t_avail in sorted(holders.items()):
            sends = sent.get((v, m["message"]), [])
            for slot, seq in sends:
                chk.check((seq % 2 == 0) == alarm, "class in the sequence number parity",
                          **mid, node=v, measured=seq, bound="even" if alarm else "odd")
            if v == m["dst"]:
                continue
            live = t_avail + wait_bound <= born + D
            hrow = dict(tag, message=m["message"], kind=m["kind"], node=v,
                        holds_from=t_avail, sent_slot=sends[0][0] if sends else None,
                        live_for_bound=live, covered_by_theorem=covered,
                        bound_wait_slots=wait_bound, bound_hop_slots=hop_bound)
            if sends:
                wait = sends[0][0] - t_avail
                hrow["wait_slots"] = wait
                hrow["hop_slots"] = wait + 1
                hrow["hop_s"] = round((wait + 1) * slot_s, 3)
                waits.append(wait)
                if covered and live:
                    chk.check(0 <= wait < wait_bound, "sent within the wait bound "
                              "(wait_sendsA / wait_sendsT)", **mid, node=v,
                              measured=wait, bound=wait_bound)
            elif covered and live and t_avail + wait_bound <= horizon:
                chk.check(False, "a live held message is sent (wait_sendsA / wait_sendsT)",
                          **mid, node=v, measured=None, bound=wait_bound)
            chk.check(len(sends) <= 1, "each node sends a message at most once (U6)",
                      **mid, node=v, measured=len(sends), bound=1)
            hop_rows.append(hrow)
        row["hop_max_slots"] = max(waits) + 1 if waits else None
        msg_rows.append(row)

    # ---- Nodes ----
    node_rows = []
    air_w = bound["air_frames_per_window"]
    air_h = bound["air_frames_per_window_plus1"]
    energy_bound = (bound["energy_nC"] + bound["cost_nC_per_slot"]["sleep"]) / NC_PER_MAH
    for nd in run["nodes"]:
        v = nd["node"]
        nid = dict(node=v)
        row = dict(tag, node=v, boot_slot=nd["boot_slot"], degree=nd["degree"],
                   slots=nd["slots"], rx_slots=nd["rx_slots"], tx_slots=nd["tx_slots"],
                   data_tx_slots=nd["data_tx_slots"], beacon_tx_slots=nd["beacon_tx_slots"],
                   sleep_slots=nd["sleep_slots"],
                   listening_fraction=round(nd["rx_slots"] / nd["slots"], 6),
                   max_window_tx_slots=nd["max_window_tx_slots"],
                   bound_window_tx_slots=air_w,
                   airtime_s=round(nd["airtime_us"] / 1e6, 4),
                   max_hour_airtime_s=round(nd["max_hour_airtime_us"] / 1e6, 4),
                   bound_hour_airtime_s=round(air_h * slot_s, 3),
                   hour_airtime_over_10pct_band=round(nd["max_hour_airtime_us"] / 360e6, 4),
                   exceeds_1pct_band=nd["max_hour_airtime_us"] > 36e6,
                   duty_cycle_violations_10pct=nd["duty_cycle_violations"],
                   energy_mah=round(nd["energy_mah"], 6),
                   bound_energy_mah=round(energy_bound, 6),
                   energy_over_bound=round(nd["energy_mah"] / energy_bound, 6),
                   frames_decoded=nd["frames_decoded"],
                   max_tx_per_message=nd["max_tx_per_message"],
                   learned_neighbours=nd["learned_neighbours"],
                   learned_non_neighbours=nd["learned_non_neighbours"],
                   freeze_slot=nd.get("freeze_slot"), frozen_residue=nd.get("frozen_residue"),
                   global_residue=final.get(v), greedy_residue=gcol[v])
        chk.check(nd["receive_us"] == nd["rx_slots"] * slot_us,
                  "RX time of the channel accounting = RX slots x slot length", **nid,
                  measured=nd["receive_us"], bound=nd["rx_slots"] * slot_us)
        chk.check(nd["extra_frames"] == 0, "one frame per slot", **nid,
                  measured=nd["extra_frames"], bound=0)
        chk.check(nd["sleep_slots"] == 0, "LSC never sleeps after boot", **nid,
                  measured=nd["sleep_slots"], bound=0)
        chk.check(nd["learned_non_neighbours"] == 0, "learned only real neighbours (LSC.exn)",
                  **nid, measured=nd["learned_non_neighbours"], bound=0)
        chk.check(nd["max_tx_per_message"] <= 1, "amplification 1 (U6)", **nid,
                  measured=nd["max_tx_per_message"], bound=1)
        chk.check(nd["max_window_tx_slots"] <= air_w,
                  "TX slots per window <= ceil(W/S) + w + 1 (airtime_split)", **nid,
                  measured=nd["max_window_tx_slots"], bound=air_w)
        chk.check(nd["max_hour_airtime_us"] <= air_h * slot_us,
                  "airtime per hour <= airSplit(W+1) slots", **nid,
                  measured=nd["max_hour_airtime_us"], bound=air_h * slot_us)
        chk.check(nd["duty_cycle_violations"] == 0, "no duty-cycle violation, 10 % band (U1)",
                  **nid, measured=nd["duty_cycle_violations"], bound=0)
        chk.check(nd["energy_mah"] <= energy_bound, "energy <= energyBoundS (U4)", **nid,
                  measured=nd["energy_mah"], bound=energy_bound)
        node_rows.append(row)

    # ---- Summary ----
    def lat_of(kind, covered_only):
        return [r["latency_slots"] for r in msg_rows if r["kind"] == kind and
                r["latency_slots"] is not None and (r["covered_by_theorem"] or not covered_only)]

    def hops_of(kind):
        return [r["hop_slots"] for r in hop_rows if r["kind"] == kind and "hop_slots" in r]

    summary = dict(tag, inside_hypotheses=inside, failed_hypotheses=hyp["failed"],
                   runs_identical=meta["runs_identical"],
                   wall_seconds_per_run=round(meta["wall_seconds_per_run"], 1))
    for kind in ("alarm", "telemetry"):
        ms = [r for r in msg_rows if r["kind"] == kind]
        lat = lat_of(kind, False)
        hp = hops_of(kind)
        D = Da if kind == "alarm" else Dt
        summary[f"{kind}_generated"] = len(ms)
        summary[f"{kind}_delivered"] = len(lat)
        summary[f"{kind}_delivery_ratio"] = round(len(lat) / len(ms), 4) if ms else None
        summary[f"{kind}_latency_max_slots"] = max(lat) if lat else None
        summary[f"{kind}_latency_max_s"] = round(max(lat) * slot_s, 2) if lat else None
        summary[f"{kind}_latency_mean_s"] = round(statistics.mean(lat) * slot_s, 2) if lat else None
        summary[f"{kind}_latency_over_path_bound_max"] = max(
            (r["latency_over_path_bound"] for r in ms if "latency_over_path_bound" in r),
            default=None)
        summary[f"{kind}_hop_max_slots"] = max(hp) if hp else None
        summary[f"{kind}_hop_max_s"] = round(max(hp) * slot_s, 2) if hp else None
        summary[f"{kind}_hop_mean_slots"] = round(statistics.mean(hp), 1) if hp else None
        summary[f"{kind}_bound_hop_slots"] = bound["hop_alarm" if kind == "alarm"
                                                   else "hop_telemetry"]
        summary[f"{kind}_bound_e2e_slots"] = bound["latency_alarm" if kind == "alarm"
                                                   else "latency_telemetry"]
        summary[f"{kind}_deadline_slots"] = D
        summary[f"{kind}_deadline_s"] = round(D * slot_s, 1)
    energy = [r["energy_mah"] for r in node_rows]
    summary.update(
        agreement_converged_after_T1_s=agreement["converged_after_T1_s"],
        agreement_bound_converge_after_T1_s=round(bound["converge_after_T1"] * slot_s, 1),
        agreement_switch_after_T1_s=agreement["agreement_after_T1_s"],
        frozen_equals_greedy=agreement["frozen_equals_greedy"],
        distance3_conflicts=agreement["distance3_conflicts"],
        interferer_class_conflicts=len(agreement["interferer_class_conflicts"]),
        hidden_interferer_pairs=hyp["hidden_interferer_pairs"],
        max_interferers=hyp["max_interferers"],
        data_frames_lost_after_agreement=missed,
        max_hour_airtime_s=max(r["max_hour_airtime_s"] for r in node_rows),
        bound_hour_airtime_s=round(air_h * slot_s, 2),
        nodes_over_1pct_band=sum(1 for r in node_rows if r["exceeds_1pct_band"]),
        duty_cycle_violations_10pct=sum(r["duty_cycle_violations_10pct"] for r in node_rows),
        energy_mah_mean=round(statistics.mean(energy), 4),
        energy_mah_max=round(max(energy), 4),
        bound_energy_mah=round(energy_bound, 4),
        energy_over_bound_max=max(r["energy_over_bound"] for r in node_rows),
        energy_mah_per_hour_max=round(max(energy) / (horizon * slot_s / 3600), 4),
        hours=round(horizon * slot_s / 3600, 3),
        frames=meta["frames"], losses=meta["losses"],
        violations=len(chk.found))
    return summary, hyp, agreement, msg_rows, hop_rows, node_rows, chk.found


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

    problems, inside_v, outside_v = [], [], []
    runs, hyps = [], []
    for path in sorted(glob.glob(os.path.join(args.raw, "*_lsc_seed*.json"))):
        if not re.match(r".+_lsc_seed\d+\.json$", os.path.basename(path)):
            continue
        run = load(path)
        meta = run["meta"]
        bound = bounds[meta["scenario"]]
        for ours, theirs in SAME_CONSTANTS:
            if meta[ours] != bound[theirs]:
                problems.append(f"{path}: {ours} = {meta[ours]} but Lean {theirs} = "
                                f"{bound[theirs]}")
        if not meta["runs_identical"]:
            problems.append(f"{path}: the two runs differ")
        summary, hyp, agreement, msgs, hops, nodes, found = analyse(run, bound)
        if hyp["inside_hypotheses"] != meta["inside_hypotheses"]:
            problems.append(f"{path}: declared inside_hypotheses = "
                            f"{meta['inside_hypotheses']} but the check gives "
                            f"{hyp['inside_hypotheses']} ({hyp['failed']})")
        (inside_v if hyp["inside_hypotheses"] else outside_v).extend(found)
        tag = {"scenario": meta["scenario"], "seed": meta["seed"]}
        hyps.append(dict(tag, **hyp, agreement=agreement))
        file_meta = dict(extra, scenario=meta["scenario"], protocol="lsc", seed=meta["seed"],
                         run_meta={k: v for k, v in meta.items()
                                   if k not in ("links", "weak_links")},
                         lean_bounds=bound, inside_hypotheses=hyp["inside_hypotheses"],
                         violations=len(found))
        stem = f"{meta['scenario']}_lsc_seed{meta['seed']}"
        dump(os.path.join(args.out, stem + "_messages.json"), msgs,
             dict(file_meta, rows="one per message; latency in slots of "
                  f"{meta['slot_ms']} ms after the hand-over"))
        dump(os.path.join(args.out, stem + "_hops.json"), hops,
             dict(file_meta, rows="one per (message, node holding it, destination "
                  "excluded): the slot it holds the message from and the slot it sends it"))
        dump(os.path.join(args.out, stem + "_nodes.json"), nodes,
             dict(file_meta, rows="one per node; slots from boot to the horizon"))
        runs.append(summary)

    seeds = sorted({r["seed"] for r in runs})
    common = dict(extra, scenarios=sorted(bounds), seeds=seeds)
    dump(os.path.join(args.out, "runs.json"), runs,
         dict(common, rows="one per run (scenario, seed)"))
    dump(os.path.join(args.out, "hypotheses.json"), hyps,
         dict(common, rows="one per run: the hypotheses of LSC.universal and "
              "LSC.universal_tele (Class3) on the scenario, and the agreement measured"))
    dump(os.path.join(args.out, "bounds.json"), lean["rows"], dict(common, **lean["meta"]))
    dump(os.path.join(args.out, "violations_inside.json"),
         inside_v + [{"check": p} for p in problems],
         dict(common, rows="measured values above their proven bounds in scenarios "
              "inside every hypothesis, and C++/Lean mismatches; empty when the "
              "simulator stays within every bound"))
    dump(os.path.join(args.out, "violations_outside.json"), outside_v,
         dict(common, rows="the same checks in scenarios outside the hypotheses "
              "(the theorems promise nothing there)"))

    print(f"{len(runs)} runs, {len(inside_v)} violations inside the hypotheses, "
          f"{len(outside_v)} outside, {len(problems)} other problems")
    if inside_v or problems:
        print("=" * 72)
        print("!!! MODELLING MISMATCH or failed check inside the hypotheses !!!")
        for v in (inside_v + [{"check": p} for p in problems])[:50]:
            print("  ", json.dumps(v))
        print("=" * 72)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
