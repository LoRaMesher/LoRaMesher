"""Beacon size cost tables for the wire versioning proposal.

Same formula as src/utils/lora_airtime.hpp and LoRaSpec/Airtime.lean
(Semtech SX127x datasheet 4.1.1.6). Read only, standalone.
"""
import math

BW = 125_000
PREAMBLE = 8
GUARD = 50          # guard_time_ms default
MARGIN = 50         # kProcessingMarginMs in CalculateMinSlotDuration
RX_MARGIN = 20      # kRxProcessingMarginMs in FitsInSlot
TRAIL = 30          # SubslotScheduler::kTrailingGuardMs
SUBSLOTS = 5        # sync_beacon_subslot_config_.num_subslots
MAX_SLOTS = 512     # LORAMESHER_MAX_SLOTS in PR 161


def ldro(sf):
    return (2 ** sf) * 1000 / BW >= 16.0


def blocks(sf, pl, crc=True, explicit=True):
    de = 1 if ldro(sf) else 0
    num = 8 * pl - 4 * sf + 28 + (16 if crc else 0) - (0 if explicit else 20)
    den = 4 * (sf - 2 * de)
    return max(0, -(-num // den))


def pay_sym(sf, pl, cr=1):
    return 8 + blocks(sf, pl) * (cr + 4)


def toa_us(sf, pl, cr=1):
    q = 4 * PREAMBLE + 17 + 4 * pay_sym(sf, pl, cr)
    return q * (2 ** sf) * 1_000_000 // (4 * BW)


def toa_ms(sf, pl, cr=1):
    """Rounded like the firmware: +0.5 then truncation."""
    return (toa_us(sf, pl, cr) + 500) // 1000


def max_packet(sf):
    return 242 if sf in (7, 8) else 115 if sf == 9 else 51


def slot_ms(sf, cr=1):
    raw = toa_ms(sf, max_packet(sf), cr) + GUARD + MARGIN
    return ((raw + 49) // 50) * 50


def subslots(slot, toa, n_cfg=SUBSLOTS, guard=GUARD):
    """SubslotScheduler::ComputeTiming. Returns (kept, offsets, last fits CanFitInSlot)."""
    def layout(n):
        total_guard = n * guard
        if total_guard >= slot:
            return None
        trail = min(TRAIL, slot // 10)
        if total_guard + trail >= slot:
            trail = 0
        txw = (slot - total_guard - trail) // n
        if txw == 0:
            return None
        return guard + txw
    kept = 1
    for n in range(n_cfg, 0, -1):
        sd = layout(n)
        if sd is not None and (n - 1) * sd + guard + toa <= slot:
            kept = n
            break
    sd = layout(kept)
    offs = [i * sd + guard for i in range(kept)]
    last_ok = offs[-1] + toa + RX_MARGIN <= slot
    return kept, offs, last_ok


def routing_bytes(n):
    return min(6 + 7 + (n - 1) * 10, 255)


def nm_tx_ms(sf, n, beacon):
    return toa_ms(sf, beacon) + toa_ms(sf, routing_bytes(n)) + 2 * toa_ms(sf, max_packet(sf))


def superframe_slots(sf, n, depth, beacon, cap=MAX_SLOTS):
    """ComputeSlotPlan for the manager, default SlotConfig (float32 effects ignored)."""
    slot = slot_ms(sf)
    active = (depth + 1) + n + 2 * (depth + 1) + min(2 * n, 100)
    duty = math.ceil(nm_tx_ms(sf, n, beacon) / 0.01 / slot)
    sleep = math.ceil(active / 0.70)
    return min(max(duty, 16, sleep, active + 2), cap), duty


def band(sf, pl):
    """First and last payload size with the same block count as pl."""
    b = blocks(sf, pl)
    lo = pl
    while lo > 1 and blocks(sf, lo - 1) == b:
        lo -= 1
    hi = pl
    while blocks(sf, hi + 1) == b:
        hi += 1
    return lo, hi


SIZES = [19, 20, 21, 22, 23, 24, 26, 28, 30, 32]
SFS = [7, 9, 10, 12]

print("== cross-check against the Lean model ==")
checks = [
    ("toa 7 20 = 57", toa_ms(7, 20), 57),
    ("toa 9 20 = 185", toa_ms(9, 20), 185),
    ("toa 12 20 = 1319", toa_ms(12, 20), 1319),
    ("toa 12 21 = toa 12 20 + 164", toa_ms(12, 21), 1319 + 164),
    ("toa 7 21 = toa 7 20", toa_ms(7, 21), 57),
    ("toa 9 21 = toa 9 20", toa_ms(9, 21), 185),
    ("toaUs 7 20 = 56576", toa_us(7, 20), 56576),
    ("toaUs 12 20 = 1318912", toa_us(12, 20), 1318912),
    ("toa 7 242 = 379", toa_ms(7, 242), 379),
    ("toa 9 115 = 615", toa_ms(9, 115), 615),
    ("toa 12 51 = 2466", toa_ms(12, 51), 2466),
    ("slotMs 7/9/12", (slot_ms(7), slot_ms(9), slot_ms(12)), (500, 750, 2600)),
    ("nmTxMs 7 10 = 989", nm_tx_ms(7, 10, 20), 989),
    ("nmTxMs 12 50 = 15270", nm_tx_ms(12, 50, 20), 15270),
    ("superframeSlots 7 10 (cap 255) = 198", superframe_slots(7, 10, 2, 20, 255)[0], 198),
    ("superframeSlots 7 50 (cap 255) = 243", superframe_slots(7, 50, 3, 20, 255)[0], 243),
    # security spec S10: SF9 CR 4/7
    ("sec spec: 20 B SF9 CR4/7 = 226", toa_ms(9, 20, 3), 226),
    ("sec spec: 26 B SF9 CR4/7 = 255", toa_ms(9, 26, 3), 255),
    ("sec spec: 27 B SF9 CR4/7 = 284", toa_ms(9, 27, 3), 284),
    ("sec spec: 115 B SF9 CR4/7 = 828", toa_ms(9, 115, 3), 828),
]
for name, got, want in checks:
    print(f"  {'OK ' if got == want else 'BAD'} {name}: {got}")

print("\n== payload symbols / airtime ms, 125 kHz, CR 4/5, preamble 8, explicit header, CRC on ==")
print("bytes | " + " | ".join(f"SF{sf} sym  ms" for sf in SFS))
for pl in SIZES:
    print(f"{pl:5d} | " + " | ".join(f"{pay_sym(sf, pl):6d} {toa_ms(sf, pl):5d}" for sf in SFS))

print("\n== bands: sizes that share one airtime ==")
for sf in [7, 8, 9, 10, 11, 12]:
    out = []
    pl = 15
    while pl <= 36:
        lo, hi = band(sf, pl)
        out.append(f"{lo}-{hi}:{toa_ms(sf, pl)}ms")
        pl = hi + 1
    step = (4 + 1) * (2 ** sf) * 1000 / BW
    print(f"SF{sf} (LDRO {'on' if ldro(sf) else 'off'}, step {step:.1f} ms): " + ", ".join(out))

print("\n== slot duration and subslots kept in a sync slot (5 configured, guard 50) ==")
for sf in SFS:
    slot = slot_ms(sf)
    print(f"SF{sf} slot {slot} ms")
    for pl in SIZES:
        k, offs, ok = subslots(slot, toa_ms(sf, pl))
        print(f"   {pl:2d} B toa {toa_ms(sf, pl):5d}: kept {k}, offsets {offs}, last fits CanFitInSlot: {ok}")

print("\n== security spec setting: SF9 CR 4/7, slot 950 ms ==")
for pl in [20, 21, 24, 26, 27, 28, 29, 30, 31]:
    t = toa_ms(9, pl, 3)
    k, offs, ok = subslots(950, t)
    print(f"   {pl:2d} B toa {t}: kept {k}, offsets {offs}, last fits: {ok}")

print("\n== manager TX per superframe, duty-cycle slots, superframe (cap 512) ==")
for sf in SFS:
    for n, depth in [(10, 2), (50, 3)]:
        base = None
        for pl in [20, 21, 22, 24, 26, 28, 32]:
            tx = nm_tx_ms(sf, n, pl)
            slots, duty = superframe_slots(sf, n, depth, pl)
            sf_ms = slots * slot_ms(sf)
            dc = 100 * tx / sf_ms
            if base is None:
                base = (tx, slots)
            print(f"SF{sf} n={n:2d} beacon {pl:2d}: tx {tx:6d} ms (+{tx - base[0]:4d}), "
                  f"duty slots wanted {duty:4d}, superframe {slots:3d} slots = {sf_ms / 1000:7.1f} s, duty {dc:.3f} %")

print("\n== extra RX and TX time per superframe for a member, relative to 21 bytes ==")
for sf in SFS:
    print(f"SF{sf}: " + ", ".join(f"{pl}B +{toa_ms(sf, pl) - toa_ms(sf, 21)}ms" for pl in SIZES))

print("\n== join request 12 vs 13 vs 14 bytes ==")
for sf in SFS:
    print(f"SF{sf}: " + ", ".join(f"{pl}B {toa_ms(sf, pl)}ms" for pl in [12, 13, 14, 15, 16]))


def subslots_fix(slot, toa, n_cfg=SUBSLOTS, guard=GUARD):
    """ComputeTiming on branch fix/subslot-tx-window: ToA must fit the TX window."""
    for n in range(n_cfg, 0, -1):
        if n * guard >= slot:
            continue
        trail = min(TRAIL, slot // 10)
        if n * guard + trail >= slot:
            trail = 0
        txw = (slot - n * guard - trail) // n
        if txw and toa <= txw:
            return n
    return 1


print("\n== subslots kept: current code (clean ones) / with fix/subslot-tx-window ==")
for sf, cr, slot in [(7, 1, slot_ms(7)), (9, 1, slot_ms(9)), (10, 1, slot_ms(10)), (12, 1, slot_ms(12)), (9, 3, 950)]:
    row = []
    for pl in [20, 21, 22, 23, 24, 26, 27, 28, 29, 30, 31, 32]:
        t = toa_ms(sf, pl, cr)
        k, offs, ok = subslots(slot, t)
        clean = k if ok else k - 1
        row.append(f"{pl}:{k}({clean})/{subslots_fix(slot, t)}")
    print(f"SF{sf} CR4/{cr + 4} slot {slot}: " + "  ".join(row))

print("\n== secured sizes (plain + 6 with 4-byte delay, plain + 7 with 3-byte delay) ==")
for sf in [7, 8, 9, 10, 11, 12]:
    print(f"SF{sf}: " + ", ".join(f"{pl}B {toa_ms(sf, pl)}ms" for pl in [26, 27, 28, 29, 30, 31]))
