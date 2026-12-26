#!/usr/bin/env python3
"""Per-packet timeline from LoRaMesher log captures of one or several nodes.

Reads the PKT_TX and PKT_RX lines described in docs/LOG_FORMAT.md, puts the
captures of all nodes on one time axis and prints, for every transmission, who
sent it and who heard it. For data frames it follows each (source,
destination, sequence) from hop to hop and says where it stopped.

Usage:
    python tools/lm_trace.py node1.log node2.log node3.log
    python tools/lm_trace.py --flows-only capture.log
    python tools/lm_trace.py --jsonl events.jsonl capture.log

Needs only the Python standard library.
"""

import argparse
import bisect
import json
import re
import statistics
import sys
from collections import defaultdict
from dataclasses import asdict, dataclass, field
from datetime import datetime
from pathlib import Path

TYPE_NAMES = {
    0x11: 'DATA', 0x12: 'DATA_BROADCAST', 0x13: 'DATA_RELIABLE',
    0x14: 'DATA_GROUP', 0x21: 'ACK', 0x23: 'PING', 0x24: 'PONG',
    0x31: 'HELLO', 0x32: 'ROUTE_TABLE', 0x41: 'SYNC_BEACON', 0x42: 'JOIN_REQUEST',
    0x43: 'JOIN_RESPONSE', 0x44: 'SLOT_REQUEST', 0x45: 'SLOT_ALLOCATION',
    0x46: 'SYNC_BEACON', 0x47: 'NM_CLAIM',
}
# Frames followed hop by hop: they have a destination node and a sequence.
FLOW_TYPES = {0x11, 0x13}
# A frame of a network with a key has these two bits set in its type byte.
KEYED_TYPE_BITS = 0x88


def plain_type(type_):
    """The message type of a type byte, with or without a network key."""
    return type_ & ~KEYED_TYPE_BITS if type_ & 0x80 else type_


def type_name(type_):
    name = TYPE_NAMES.get(plain_type(type_))
    if name is None:
        return f'0x{type_:02X}'
    return name + '*' if type_ & 0x80 else name
BROADCAST = 'FFFF'

ANSI_RE = re.compile(r'\x1b\[[0-9;]*m')
NODE_RE = re.compile(r'\[0x([0-9A-Fa-f]{1,4})\]')
FILENAME_NODE_RE = re.compile(r'[-_]([0-9A-Fa-f]{4})\.(?:log|txt)$')

# Timestamps a capture can put in front of a line, see docs/LOG_FORMAT.md.
TS_MS_RE = re.compile(r'\[(\d+) ms\]')
TS_TIME_RE = re.compile(r'^(\d{1,2}):(\d{2}):(\d{2})\.(\d{3})\s*>')
TS_BRACKET_DATE_RE = re.compile(
    r'^\[(\d{4})-(\d{2})-(\d{2}) (\d{2}):(\d{2}):(\d{2})(?:\.(\d{1,3}))?\]')
TS_DATE_RE = re.compile(
    r'^(\d{4})-(\d{2})-(\d{2}) (\d{2})-(\d{2})-(\d{2})\.(\d+)')

PKT_RE = re.compile(
    r'PKT_(TX|RX) (dst|src)=0x([0-9A-Fa-f]+) (?:src|dst)=0x([0-9A-Fa-f]+) '
    r'type=0x([0-9A-Fa-f]+) size=(\d+)'
    r'(?: rssi=(-?\d+\.?\d*) snr=(-?\d+\.?\d*))?'
    r'(?: via=(-|0x[0-9A-Fa-f]+) seq=(-|\d+) slot=(\d+) sf=(\d+) t=(\d+) '
    r'res=(\w+)(?: off=(\d+) fid=([0-9A-Fa-f]{4}))?)?')


@dataclass
class Packet:
    """One PKT_TX or PKT_RX line."""
    direction: str          # 'TX' or 'RX'
    node: str               # node that wrote the line, 4 hex digits
    src: str
    dst: str
    type: int
    size: int
    host_ms: float = None   # timestamp the capture put on the line
    node_ms: int = None     # t= field, the node's own clock
    time_ms: float = None   # position on the common time axis
    rssi: float = None
    snr: float = None
    via: str = None
    seq: int = None
    slot: int = None
    superframe: int = None
    result: str = None
    offset_ms: int = None   # off= field, ms into the slot
    fid: str = None         # fid= field, the same for one transmission
    file: str = ''
    line_no: int = 0

    @property
    def type_name(self):
        return type_name(self.type)

    def key(self):
        """What a transmission and its receptions have in common."""
        return (self.type, self.src, self.dst, self.size, self.seq, self.via)

    def same_frame(self, other):
        """False when both lines carry a frame identifier and they differ.

        Lines of captures made before fid= was added have none and are
        paired on key() alone.
        """
        return self.fid is None or other.fid is None or self.fid == other.fid


@dataclass
class Transmission:
    """One PKT_TX line and the PKT_RX lines of the nodes that heard it."""
    tx: Packet
    heard: list = field(default_factory=list)


def parse_host_timestamp(line, state):
    """Returns the capture timestamp of a line in ms, or None."""
    m = TS_MS_RE.search(line)
    if m:
        return float(m.group(1))
    m = TS_TIME_RE.match(line)
    if m:
        h, mi, s, ms = (int(g) for g in m.groups())
        raw = (h * 3600 + mi * 60 + s) * 1000 + ms
        # A jump back of more than 12 h is midnight
        if state.get('prev') is not None and raw < state['prev'] - 43200000:
            state['day'] = state.get('day', 0) + 86400000
        state['prev'] = raw
        return float(raw + state.get('day', 0))
    m = TS_BRACKET_DATE_RE.match(line)
    if m:
        y, mo, d, h, mi, s = (int(g) for g in m.groups()[:6])
        ms = int((m.group(7) or '0').ljust(3, '0'))
        return datetime(y, mo, d, h, mi, s).timestamp() * 1000 + ms
    m = TS_DATE_RE.match(line)
    if m:
        y, mo, d, h, mi, s = (int(g) for g in m.groups()[:6])
        ms = int(m.group(7)[:3].ljust(3, '0'))
        return datetime(y, mo, d, h, mi, s).timestamp() * 1000 + ms
    return None


def parse_file(path):
    """Returns the Packet list of one capture file, in file order."""
    packets = []
    name = Path(path).name
    file_node = None
    m = FILENAME_NODE_RE.search(name)
    if m:
        file_node = m.group(1).upper()
    state = {}
    with open(path, 'r', encoding='utf-8', errors='replace') as handle:
        for line_no, raw in enumerate(handle, 1):
            if 'PKT_' not in raw:
                continue
            line = ANSI_RE.sub('', raw).strip()
            m = PKT_RE.search(line)
            if not m:
                continue
            first_is_dst = m.group(2) == 'dst'
            first, second = m.group(3).upper(), m.group(4).upper()
            dst, src = (first, second) if first_is_dst else (second, first)
            node_match = NODE_RE.search(line[:m.start()])
            node = (node_match.group(1).upper().zfill(4) if node_match
                    else file_node)
            if node is None:
                # Without a tag the sender of a PKT_TX is its source only
                # for frames that were not forwarded
                node = src if m.group(1) == 'TX' else '????'
            packet = Packet(
                direction=m.group(1), node=node, src=src.zfill(4),
                dst=dst.zfill(4), type=int(m.group(5), 16),
                size=int(m.group(6)),
                host_ms=parse_host_timestamp(line, state),
                file=name, line_no=line_no)
            if m.group(7) is not None:
                packet.rssi = float(m.group(7))
                packet.snr = float(m.group(8))
            if m.group(9) is not None:
                packet.via = (None if m.group(9) == '-'
                              else m.group(9)[2:].upper().zfill(4))
                packet.seq = None if m.group(10) == '-' else int(m.group(10))
                packet.slot = int(m.group(11))
                packet.superframe = int(m.group(12))
                packet.node_ms = int(m.group(13))
                packet.result = m.group(14)
            if m.group(15) is not None:
                packet.offset_ms = int(m.group(15))
                packet.fid = m.group(16).upper()
            packets.append(packet)
    return packets


def node_clock_offsets(packets, bucket_ms=20):
    """Offset of every node's clock against a reference node.

    For each pair of nodes the difference between the t= of a PKT_RX and the
    t= of each PKT_TX with the same frame fields is collected, and the value
    most of them agree on is the clock difference plus the time on air. Where
    both directions of a link were heard the time on air cancels out.

    Returns (offsets, reference): offsets[node] is added to a node's clock to
    get reference time. Nodes that share no frame with the rest keep 0.
    """
    tx_by_key = defaultdict(list)
    for p in packets:
        if p.direction == 'TX' and p.node_ms is not None:
            tx_by_key[p.key()].append(p)

    diffs = defaultdict(list)   # (tx node, rx node) -> [rx t - tx t]
    for p in packets:
        if p.direction != 'RX' or p.node_ms is None:
            continue
        for tx in tx_by_key.get(p.key(), ())[:400]:
            if tx.node != p.node and p.same_frame(tx):
                diffs[(tx.node, p.node)].append(p.node_ms - tx.node_ms)

    def most_agreed(values):
        buckets = defaultdict(list)
        for v in values:
            buckets[round(v / bucket_ms)].append(v)
        best = max(buckets, key=lambda b: (len(buckets[b])
                                           + len(buckets.get(b - 1, ()))
                                           + len(buckets.get(b + 1, ()))))
        near = buckets[best] + buckets.get(best - 1, []) + buckets.get(
            best + 1, [])
        return statistics.median(near)

    forward = {pair: most_agreed(v) for pair, v in diffs.items()}
    # delta[(a, b)] = clock of b minus clock of a, support = frames behind it
    delta, support = {}, {}
    for (a, b), d_ab in forward.items():
        if (b, a) in forward:
            delta[(a, b)] = (d_ab - forward[(b, a)]) / 2.0
        else:
            delta[(a, b)] = d_ab
        delta.setdefault((b, a), -delta[(a, b)])
        count = len(diffs[(a, b)]) + len(diffs.get((b, a), ()))
        support[(a, b)] = support[(b, a)] = count

    nodes = sorted({p.node for p in packets})
    if not nodes:
        return {}, None
    reference = max(nodes, key=lambda n: sum(
        c for (a, _), c in support.items() if a == n))
    # Grow a tree from the reference over the best supported pairs first, so
    # a pair that shares one relayed frame does not decide a clock
    clock = {reference: 0.0}    # node clock minus reference clock
    while True:
        edges = [(support[(a, b)], a, b) for (a, b) in delta
                 if a in clock and b not in clock]
        if not edges:
            break
        _, a, b = max(edges)
        clock[b] = clock[a] + delta[(a, b)]
    return {n: -clock.get(n, 0.0) for n in nodes}, reference


def place_on_common_axis(packets, clock='auto'):
    """Sets time_ms of every packet. Returns a description of the axis."""
    have_host = all(p.host_ms is not None for p in packets)
    have_node = all(p.node_ms is not None for p in packets)
    if clock == 'auto':
        clock = 'host' if have_host else 'node'
    if clock == 'host':
        if not have_host:
            raise SystemExit('Some lines have no capture timestamp. '
                             'Use --clock node with captures that have t=.')
        for p in packets:
            p.time_ms = p.host_ms
        return 'capture timestamps'
    if not have_node:
        raise SystemExit('Some PKT lines have no t= field (capture made '
                         'before it was added). Use --clock host.')
    offsets, reference = node_clock_offsets(packets)
    for p in packets:
        p.time_ms = p.node_ms + offsets.get(p.node, 0.0)
    shown = ', '.join(f'{n}{offsets[n]:+.0f}ms' for n in sorted(offsets))
    return f'node clocks aligned on 0x{reference} ({shown})'


def match_transmissions(packets, window_ms=3000.0, early_ms=150.0):
    """Pairs every PKT_RX with the PKT_TX it is the reception of.

    A reception belongs to the latest transmission of the same frame by
    another node that started at most @p window_ms before it. Clock alignment
    is not exact, so a reception may also sit up to @p early_ms before its
    transmission.
    """
    transmissions = [Transmission(tx=p) for p in sorted(
        (p for p in packets if p.direction == 'TX'), key=lambda p: p.time_ms)]
    by_key = defaultdict(list)
    for t in transmissions:
        by_key[t.tx.key()].append(t)
    times = {key: [t.tx.time_ms for t in ts] for key, ts in by_key.items()}

    orphans = []
    receptions = sorted((p for p in packets if p.direction == 'RX'),
                        key=lambda p: p.time_ms)
    for p in receptions:
        candidates = by_key.get(p.key(), [])
        index = bisect.bisect_right(times.get(p.key(), []),
                                    p.time_ms + early_ms) - 1
        best = None
        while index >= 0:
            t = candidates[index]
            if p.time_ms - t.tx.time_ms > window_ms:
                break
            if (t.tx.node != p.node and p.same_frame(t.tx)
                    and all(h.node != p.node for h in t.heard)):
                best = t
                break
            index -= 1
        if best is None:
            orphans.append(p)
        else:
            best.heard.append(p)
    return transmissions, orphans


def expected_receiver(tx):
    """Node a transmission is meant for on this hop, or None if any.

    Only a frame with a next hop names its receiver. A join frame has a
    unicast destination and still travels through a sponsor, so frames
    without via= are counted for every node that heard them.
    """
    if tx.via and tx.via != BROADCAST:
        return tx.via
    return None


def build_flows(transmissions):
    """Follows each data frame (source, destination, sequence) hop by hop."""
    flows = defaultdict(list)
    for t in transmissions:
        if plain_type(t.tx.type) in FLOW_TYPES and t.tx.seq is not None:
            flows[(t.tx.src, t.tx.dst, t.tx.seq, t.tx.type)].append(t)

    results = []
    for (src, dst, seq, type_), hops in flows.items():
        hops.sort(key=lambda t: t.tx.time_ms)
        path, outcome, lost_at = [], 'IN FLIGHT', None
        delivered_ms = None
        for t in hops:
            target = expected_receiver(t.tx)
            heard_by = {h.node: h for h in t.heard}
            ok = target in heard_by if target else bool(heard_by)
            path.append((t.tx.node, target, ok, t))
            if dst in heard_by and delivered_ms is None:
                delivered_ms = heard_by[dst].time_ms
        if delivered_ms is not None:
            outcome = 'DELIVERED'
        else:
            sender, target, ok, _ = path[-1]
            if not ok:
                outcome, lost_at = 'LOST', f'0x{sender} -> 0x{target or "?"}'
            else:
                outcome, lost_at = 'STOPPED', f'at 0x{target}'
        attempts = defaultdict(int)
        for sender, target, _, _ in path:
            attempts[(sender, target)] += 1
        results.append({
            'src': src, 'dst': dst, 'seq': seq,
            'type': type_name(type_),
            'first_ms': hops[0].tx.time_ms, 'delivered_ms': delivered_ms,
            'outcome': outcome, 'where': lost_at, 'path': path,
            'retransmissions': sum(n - 1 for n in attempts.values()),
        })
    results.sort(key=lambda f: f['first_ms'])
    return results


def link_table(transmissions):
    """Frames sent and heard per (sender, receiver) pair."""
    nodes = sorted({t.tx.node for t in transmissions}
                   | {h.node for t in transmissions for h in t.heard})
    sent = defaultdict(int)
    heard = defaultdict(int)
    rssi = defaultdict(list)
    for t in transmissions:
        target = expected_receiver(t.tx)
        receivers = [target] if target else [n for n in nodes
                                             if n != t.tx.node]
        heard_by = {h.node: h for h in t.heard}
        for r in receivers:
            sent[(t.tx.node, r)] += 1
            if r in heard_by:
                heard[(t.tx.node, r)] += 1
                if heard_by[r].rssi is not None:
                    rssi[(t.tx.node, r)].append(heard_by[r].rssi)
    rows = []
    for pair in sorted(sent):
        if heard[pair] == 0 and expected_receiver_never(pair, transmissions):
            continue
        mean = statistics.mean(rssi[pair]) if rssi[pair] else None
        rows.append((pair[0], pair[1], sent[pair], heard[pair], mean))
    return rows


def expected_receiver_never(pair, transmissions):
    """True for a pair that only shares broadcasts and never heard one."""
    sender, receiver = pair
    return not any(t.tx.node == sender and expected_receiver(t.tx) == receiver
                   for t in transmissions)


def fmt_time(ms, base):
    return f'{(ms - base) / 1000.0:10.3f}'


def print_timeline(transmissions, base, out):
    out.write('TIMELINE  (time in s from the first packet)\n')
    out.write(f'{"time":>10}  {"slot":>4}  {"sender":<6}  {"frame":<15} '
              f'{"src":<6} {"dst":<6} {"via":<6} {"seq":>3} {"B":>3}  heard by\n')
    for t in transmissions:
        p = t.tx
        target = expected_receiver(p)
        heard = []
        for h in sorted(t.heard, key=lambda h: h.node):
            text = f'0x{h.node}'
            if h.rssi is not None:
                text += f'({h.rssi:.0f}dBm)'
            if h.result not in (None, 'ok'):
                text += f'[{h.result}]'
            heard.append(text)
        note = ''
        if p.result not in (None, 'ok'):
            note = f'  TX FAILED {p.result}'
        elif target and target not in {h.node for h in t.heard}:
            note = f'  LOST: 0x{target} did not hear it'
        out.write(
            f'{fmt_time(p.time_ms, base)}  '
            f'{p.slot if p.slot is not None else "-":>4}  0x{p.node:<4}  '
            f'{p.type_name:<15} 0x{p.src:<4} 0x{p.dst:<4} '
            f'{("0x" + p.via) if p.via else "-":<6} '
            f'{p.seq if p.seq is not None else "-":>3} {p.size:>3}  '
            f'{", ".join(heard) if heard else "nobody"}{note}\n')


def print_flows(flows, base, out):
    out.write('\nDATA FLOWS  (source, destination, sequence followed hop by '
              'hop)\n')
    if not flows:
        out.write('  none: the capture has no data frames with seq=\n')
        return
    for f in flows:
        hops = []
        for sender, target, ok, t in f['path']:
            mark = '->' if ok else '-x'
            hops.append(f'0x{sender} {mark} 0x{target or "any"} '
                        f'@{fmt_time(t.tx.time_ms, base).strip()}')
        latency = ''
        if f['delivered_ms'] is not None:
            latency = f' in {(f["delivered_ms"] - f["first_ms"]) / 1000:.3f} s'
        where = f' {f["where"]}' if f['where'] else ''
        retries = (f', {f["retransmissions"]} retransmission(s)'
                   if f['retransmissions'] else '')
        out.write(f'  {f["type"]} 0x{f["src"]} -> 0x{f["dst"]} seq={f["seq"]}: '
                  f'{f["outcome"]}{where}{latency}{retries}\n')
        for hop in hops:
            out.write(f'      {hop}\n')


def print_links(rows, out):
    out.write('\nLINKS  (frames a node sent that the other one logged)\n')
    out.write(f'  {"sender":<7} {"receiver":<8} {"sent":>5} {"heard":>5} '
              f'{"ratio":>6}  mean RSSI\n')
    for sender, receiver, sent, heard, mean in rows:
        ratio = 100.0 * heard / sent if sent else 0.0
        rssi = f'{mean:.1f} dBm' if mean is not None else '-'
        out.write(f'  0x{sender:<5} 0x{receiver:<6} {sent:>5} {heard:>5} '
                  f'{ratio:>5.0f}%  {rssi}\n')


def write_jsonl(transmissions, orphans, path):
    with open(path, 'w', encoding='utf-8') as handle:
        for t in transmissions:
            record = asdict(t.tx)
            record['type_name'] = t.tx.type_name
            record['heard_by'] = [
                {'node': h.node, 'rssi': h.rssi, 'snr': h.snr,
                 'time_ms': h.time_ms, 'result': h.result} for h in t.heard]
            handle.write(json.dumps(record) + '\n')
        for p in orphans:
            record = asdict(p)
            record['type_name'] = p.type_name
            record['unmatched'] = True
            handle.write(json.dumps(record) + '\n')


def analyse(paths, clock='auto', window_ms=3000.0):
    """Parses the captures and returns everything the report prints."""
    packets = []
    for path in paths:
        packets.extend(parse_file(path))
    if not packets:
        raise SystemExit('No PKT_TX or PKT_RX line found. Build with '
                         '-DLORAMESHER_LOG_LEVEL=1 or 0.')
    axis = place_on_common_axis(packets, clock)
    transmissions, orphans = match_transmissions(packets, window_ms)
    return {
        'packets': packets, 'axis': axis, 'transmissions': transmissions,
        'orphans': orphans, 'flows': build_flows(transmissions),
        'links': link_table(transmissions),
        'base_ms': min(p.time_ms for p in packets),
    }


def report(result, out, flows_only=False):
    packets = result['packets']
    nodes = sorted({p.node for p in packets})
    sent = sum(1 for p in packets if p.direction == 'TX')
    out.write(f'{len(nodes)} nodes ({", ".join("0x" + n for n in nodes)}), '
              f'{sent} frames sent, {len(packets) - sent} receptions, '
              f'time axis: {result["axis"]}\n')
    if result['orphans']:
        out.write(f'{len(result["orphans"])} receptions have no matching '
                  f'PKT_TX in the captures (sender not captured)\n')
    out.write('\n')
    if not flows_only:
        print_timeline(result['transmissions'], result['base_ms'], out)
    print_flows(result['flows'], result['base_ms'], out)
    print_links(result['links'], out)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('logs', nargs='+', help='capture files, one per '
                        'node or one for all nodes')
    parser.add_argument('--clock', choices=('auto', 'host', 'node'),
                        default='auto', help='time axis: the timestamps the '
                        'capture put on the lines (host), or the t= field of '
                        'each node aligned through the frames they share '
                        '(node). auto takes host when every line has one')
    parser.add_argument('--window', type=float, default=3000.0,
                        help='ms after a PKT_TX in which a PKT_RX of the '
                        'same frame counts as its reception')
    parser.add_argument('--flows-only', action='store_true',
                        help='leave the timeline out')
    parser.add_argument('--jsonl', metavar='FILE', help='also write one '
                        'JSON object per transmission to FILE')
    args = parser.parse_args(argv)

    result = analyse(args.logs, args.clock, args.window)
    report(result, sys.stdout, args.flows_only)
    if args.jsonl:
        write_jsonl(result['transmissions'], result['orphans'], args.jsonl)
    return 0


if __name__ == '__main__':
    sys.exit(main())
