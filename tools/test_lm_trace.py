"""Tests of tools/lm_trace.py on captures of the native three node tests.

testdata/three_node_chain_release_3_0_0.log is a capture of release 3.0.0,
whose packet lines end at size= and snr=. The other two captures have the
full lines of docs/LOG_FORMAT.md. All three are INFO level logs of
BasicRoutingTests.ThreeNodeChain and
GroupAckTests.ReliableUnicastRetransmitsThenSucceeds.

Run: python -m unittest discover -s tools -p "test_*.py"
"""

import io
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import lm_trace  # noqa: E402

DATA = Path(__file__).resolve().parent / 'testdata'
RELEASE = DATA / 'three_node_chain_release_3_0_0.log'
CHAIN = DATA / 'three_node_chain.log'
RETRANSMIT = DATA / 'reliable_retransmit.log'


class ReleaseCaptureTest(unittest.TestCase):
    """Lines without via=, seq=, slot=, sf=, t= and res=."""

    def setUp(self):
        self.result = lm_trace.analyse([RELEASE])

    def test_every_packet_line_is_read(self):
        packets = self.result['packets']
        self.assertEqual(sum(p.direction == 'TX' for p in packets), 26)
        self.assertEqual(sum(p.direction == 'RX' for p in packets), 31)
        self.assertEqual({p.node for p in packets}, {'1000', '1001', '1002'})

    def test_receptions_are_paired_with_their_transmission(self):
        self.assertEqual(self.result['orphans'], [])
        heard = sum(len(t.heard) for t in self.result['transmissions'])
        self.assertEqual(heard, 31)

    def test_there_are_no_flows_without_sequence_numbers(self):
        self.assertEqual(self.result['flows'], [])
        self.assertEqual(self.result['axis'], 'capture timestamps')

    def test_node_clock_is_refused(self):
        with self.assertRaises(SystemExit):
            lm_trace.analyse([RELEASE], clock='node')


class FullLineCaptureTest(unittest.TestCase):
    def setUp(self):
        self.result = lm_trace.analyse([CHAIN])

    def test_same_packets_as_the_release_capture(self):
        packets = self.result['packets']
        self.assertEqual(sum(p.direction == 'TX' for p in packets), 26)
        self.assertEqual(sum(p.direction == 'RX' for p in packets), 31)
        self.assertEqual(self.result['orphans'], [])

    def test_fields_of_a_forwarded_data_frame(self):
        forwarded = [t for t in self.result['transmissions']
                     if t.tx.type == 0x11 and t.tx.node == '1001']
        self.assertEqual(len(forwarded), 1)
        tx = forwarded[0].tx
        self.assertEqual((tx.src, tx.dst, tx.via, tx.seq),
                         ('1000', '1002', '1002', 229))
        self.assertEqual((tx.size, tx.slot, tx.result), (13, 8, 'ok'))
        self.assertEqual(tx.node_ms, 1034049)
        self.assertEqual(sorted(h.node for h in forwarded[0].heard),
                         ['1000', '1002'])

    def test_data_frame_is_followed_over_two_hops(self):
        flows = self.result['flows']
        self.assertEqual(len(flows), 1)
        flow = flows[0]
        self.assertEqual((flow['src'], flow['dst'], flow['seq']),
                         ('1000', '1002', 229))
        self.assertEqual(flow['outcome'], 'DELIVERED')
        self.assertEqual([(s, t, ok) for s, t, ok, _ in flow['path']],
                         [('1000', '1001', True), ('1001', '1002', True)])
        self.assertAlmostEqual(flow['delivered_ms'] - flow['first_ms'], 1046)

    def test_report_names_the_flow_and_the_links(self):
        out = io.StringIO()
        lm_trace.report(self.result, out)
        text = out.getvalue()
        self.assertIn('DATA 0x1000 -> 0x1002 seq=229: DELIVERED in 1.046 s',
                      text)
        self.assertRegex(text, r'0x1000 +0x1001 +11 +11 +100%')
        self.assertIn('SYNC_BEACON', text)

    def test_jsonl_has_one_object_per_transmission(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'events.jsonl'
            lm_trace.write_jsonl(self.result['transmissions'],
                                 self.result['orphans'], path)
            rows = [json.loads(line) for line in path.read_text().splitlines()]
        self.assertEqual(len(rows), 26)
        data = [r for r in rows if r['type_name'] == 'DATA']
        self.assertEqual(len(data), 2)
        self.assertEqual(data[0]['heard_by'][0]['node'], '1001')


class NodeClockTest(unittest.TestCase):
    """One file per node, no capture timestamps, every node its own clock."""

    SHIFT_MS = {'1000': 0, '1001': 250000, '1002': -70000}

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        lines = {node: [] for node in self.SHIFT_MS}
        for line in CHAIN.read_text().splitlines():
            m = re.match(r'\[\d+ ms\] (\[\w+\] \[0x(\w{4})\] .*)', line)
            if not m or m.group(2) not in lines:
                continue
            node = m.group(2)
            text = re.sub(
                r' t=(\d+)',
                lambda t: f' t={int(t.group(1)) + self.SHIFT_MS[node]}',
                m.group(1))
            lines[node].append(text)
        self.files = []
        for node, node_lines in lines.items():
            path = Path(self.folder.name) / f'node-{node}.log'
            path.write_text('\n'.join(node_lines) + '\n')
            self.files.append(path)

    def tearDown(self):
        self.folder.cleanup()

    def test_clocks_are_aligned_through_shared_frames(self):
        packets = []
        for path in self.files:
            packets.extend(lm_trace.parse_file(path))
        offsets, reference = lm_trace.node_clock_offsets(packets)
        for node, shift in self.SHIFT_MS.items():
            expected = self.SHIFT_MS[reference] - shift
            self.assertAlmostEqual(offsets[node], expected, delta=40,
                                   msg=f'node {node}')

    def test_flow_is_still_followed(self):
        result = lm_trace.analyse(self.files)
        self.assertTrue(result['axis'].startswith('node clocks aligned'))
        self.assertEqual(result['orphans'], [])
        self.assertEqual([f['outcome'] for f in result['flows']],
                         ['DELIVERED'])
        self.assertEqual(len(result['flows'][0]['path']), 2)


class LostFrameTest(unittest.TestCase):
    def setUp(self):
        self.result = lm_trace.analyse([RETRANSMIT])

    def test_lost_attempts_are_named_with_their_link(self):
        flows = self.result['flows']
        self.assertEqual([f['type'] for f in flows], ['DATA_RELIABLE'] * 3)
        self.assertEqual([f['outcome'] for f in flows],
                         ['LOST', 'LOST', 'DELIVERED'])
        self.assertEqual(flows[0]['where'], '0x1000 -> 0x1001')

    def test_timeline_marks_the_lost_frame(self):
        out = io.StringIO()
        lm_trace.report(self.result, out)
        lost = [line for line in out.getvalue().splitlines()
                if 'LOST: 0x1001 did not hear it' in line]
        self.assertEqual(len(lost), 2)
        self.assertIn('DATA_RELIABLE', lost[0])

    def test_ack_is_paired(self):
        acks = [t for t in self.result['transmissions'] if t.tx.type == 0x21]
        self.assertEqual(len(acks), 1)
        self.assertEqual([h.node for h in acks[0].heard], ['1000'])


class FrameIdentifierTest(unittest.TestCase):
    """Lines that end with off= and fid=."""

    LINES = [
        '[1033050 ms] [INFO] [0x1000] PKT_TX dst=0x1002 src=0x1000 type=0x11 '
        'size=13 via=0x1001 seq=247 slot=6 sf=4 t=1033050 res=ok off=50 '
        'fid=F488',
        '[1033097 ms] [INFO] [0x1001] PKT_RX src=0x1000 dst=0x1002 type=0x11 '
        'size=13 rssi=-100.0 snr=0.0 via=0x1001 seq=247 slot=6 sf=4 '
        't=1033097 res=ok off=98 fid=F488',
        '[1033098 ms] [INFO] [0x1002] PKT_RX src=0x1000 dst=0x1002 type=0x11 '
        'size=13 rssi=-100.0 snr=0.0 via=0x1001 seq=247 slot=6 sf=4 '
        't=1033098 res=ok off=98 fid=0BAD',
    ]

    def analyse(self, lines):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'capture.log'
            path.write_text('\n'.join(lines) + '\n', encoding='utf-8')
            return lm_trace.analyse([path])

    def test_fields_are_read(self):
        packets = self.analyse(self.LINES)['packets']
        self.assertEqual([p.fid for p in packets], ['F488', 'F488', '0BAD'])
        self.assertEqual([p.offset_ms for p in packets], [50, 98, 98])
        self.assertEqual(packets[0].result, 'ok')

    def test_reception_with_another_identifier_is_not_paired(self):
        result = self.analyse(self.LINES)
        heard = result['transmissions'][0].heard
        self.assertEqual([h.node for h in heard], ['1001'])
        self.assertEqual([p.node for p in result['orphans']], ['1002'])

    def test_line_without_identifier_is_paired_on_its_fields(self):
        older = self.LINES[2].replace(' off=98 fid=0BAD', '')
        result = self.analyse(self.LINES[:2] + [older])
        heard = result['transmissions'][0].heard
        self.assertEqual(sorted(h.node for h in heard), ['1001', '1002'])


if __name__ == '__main__':
    unittest.main()
