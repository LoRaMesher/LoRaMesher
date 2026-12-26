// Runs the two log parsers of log_analyzer.html without a browser and checks
// what they read from the captures in tools/testdata and from a few lines
// given here. The page has a parser in a web worker and the same parser on
// the main thread: both are run and must agree.
//
// Run: node tools/check_log_analyzer.js
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const root = path.resolve(__dirname, '..');
const html = fs.readFileSync(path.join(root, 'log_analyzer.html'), 'utf8').replace(/\r\n/g, '\n');
const script = html.slice(html.indexOf('<script>') + '<script>'.length);

// Worker parser: its source is a template literal in the page.
const workerOpen = 'const _workerCode = `';
const workerStart = script.indexOf(workerOpen) + workerOpen.length;
const workerEnd = script.indexOf('`;\n        const _workerBlob');
assert(workerStart > workerOpen.length && workerEnd > workerStart, 'worker source not found');
const workerSource = vm.runInNewContext('`' + script.slice(workerStart, workerEnd) + '`');

function runWorker(text) {
    let done = null;
    const self = { postMessage: (m) => { if (m.type === 'done') done = m; } };
    vm.runInContext(workerSource, vm.createContext({ self, TextDecoder }));
    self.onmessage({ data: { fileId: 'f', buffer: new TextEncoder().encode(text).buffer, fileName: 'x.log' } });
    return { messages: done.messages, events: done.events, nodes: done.nodes.map(n => n.id), timeRange: done.timeRange };
}

// Main-thread parser: the helpers at the top of the script and two methods
// of the analyzer class.
function methodSource(name) {
    const start = script.indexOf('\n            ' + name + '(');
    assert(start >= 0, name + ' not found');
    let depth = 0;
    let i = script.indexOf('{', start);
    for (; i < script.length; i++) {
        if (script[i] === '{') depth++;
        else if (script[i] === '}' && --depth === 0) break;
    }
    return script.slice(start, i + 1);
}
const helpers = script.slice(0, script.indexOf('// ── Canvas Timeline constants'));
const mainContext = vm.createContext({});
vm.runInContext(helpers + '\nclass Parser {' + methodSource('parseLogFile') +
    methodSource('parseLineForFile') + '}\nthis.Parser = Parser;', mainContext);

function runMain(text) {
    const fileData = { id: 'f', content: text, nodes: new Map(), timeRange: { start: 0, end: 0 } };
    new mainContext.Parser().parseLogFile(fileData);
    return { messages: fileData.messages, events: fileData.events, nodes: [...fileData.nodes.keys()], timeRange: fileData.timeRange };
}

function count(messages, direction) {
    return messages.filter(m => m.direction === direction).length;
}

// Parses with both parsers, checks that they agree and returns one result.
function parse(text) {
    const worker = runWorker(text);
    const main = runMain(text);
    const plain = (r) => JSON.stringify({ messages: r.messages, events: r.events });
    assert.strictEqual(plain(worker), plain(main), 'worker and main-thread parser differ');
    // Plain copies, so the checks compare values and not objects of the
    // parser's own context
    return JSON.parse(JSON.stringify(worker));
}

function capture(name) {
    return fs.readFileSync(path.join(__dirname, 'testdata', name), 'utf8');
}

const checks = {
    'capture of release 3.0.0: every packet line, no unknown type'() {
        const r = parse(capture('three_node_chain_release_3_0_0.log'));
        assert.strictEqual(count(r.messages, 'transmitted'), 26);
        assert.strictEqual(count(r.messages, 'received'), 31);
        assert(r.messages.every(m => m.typeName !== 'UNKNOWN'));
        assert(r.messages.every(m => m.slot === undefined));
        assert.strictEqual(r.events.filter(e => e.type === 'slot_transition').length, 199);
    },

    'capture with the full packet lines: same packets, new fields read'() {
        const r = parse(capture('three_node_chain.log'));
        assert.strictEqual(count(r.messages, 'transmitted'), 26);
        assert.strictEqual(count(r.messages, 'received'), 31);
        assert(r.messages.every(m => Number.isInteger(m.slot) && m.result === 'ok'));
        const forwarded = r.messages.find(m => m.typeName === 'DATA' && m.nodeId === '1001' && m.direction === 'transmitted');
        assert.strictEqual(forwarded.via, '1002');
        assert.strictEqual(forwarded.seq, 229);
        assert.strictEqual(forwarded.slot, 8);
        assert.strictEqual(forwarded.nodeTime, 1034049);
        assert.strictEqual(forwarded.size, 13);
        const beacon = r.messages.find(m => m.typeName === 'SYNC_BEACON' && m.direction === 'received');
        assert.strictEqual(beacon.via, null);
        assert.strictEqual(beacon.seq, null);
        assert.strictEqual(beacon.rssi, -100);
    },

    'reliable data and its ACK have a name'() {
        const r = parse(capture('reliable_retransmit.log'));
        assert.strictEqual(r.messages.filter(m => m.typeName === 'DATA_RELIABLE' && m.direction === 'transmitted').length, 3);
        assert.strictEqual(r.messages.filter(m => m.typeName === 'ACK' && m.direction === 'received').length, 1);
        assert(r.messages.every(m => m.typeName !== 'UNKNOWN'));
    },

    'failed result is kept'() {
        const r = parse('[5 ms] [INFO] [0x1000] PKT_TX dst=0x1001 src=0x1000 type=0x11 size=13 via=0x1001 seq=7 slot=2 sf=3 t=5 res=err5\n');
        assert.strictEqual(r.messages[0].result, 'err5');
    },

    'slot table with one log line per row adds nothing'() {
        const r = parse([
            '[1000000 ms] [DEBUG] [0x1000] SlotTable[16] NM=1000 hop=0:',
            '[1000000 ms] [DEBUG] [0x1000] 00|ST CT TX TX .. .. .. .. .. .. .. .. .. .. DR DR',
            '[1000000 ms] [DEBUG] [0x1000]   TX:#2-3(self)',
            '[1000050 ms] [INFO] [0x1000] PKT_TX dst=0xFFFF src=0x1000 type=0x46 size=21 via=- seq=- slot=0 sf=1 t=1000050 res=ok',
        ].join('\n'));
        assert.deepStrictEqual(r.nodes, ['1000']);
        assert.strictEqual(r.messages.length, 1);
        assert.strictEqual(r.events.length, 0);
        assert.deepStrictEqual(r.timeRange, { start: 1000000, end: 1000050 });
    },

    'both beacon types are read as a sync beacon'() {
        const r = parse([
            '[1000050 ms] [INFO] [0x1000] PKT_TX dst=0xFFFF src=0x1000 type=0x41 size=24 via=- seq=- slot=0 sf=1 t=1000050 res=ok',
            '[2000050 ms] [INFO] [0x1000] PKT_TX dst=0xFFFF src=0x1000 type=0x46 size=21 via=- seq=- slot=0 sf=2 t=2000050 res=ok',
        ].join('\n'));
        assert.strictEqual(r.messages.length, 2);
        for (const m of r.messages) {
            assert.strictEqual(m.typeName, 'SYNC_BEACON');
            assert.strictEqual(m.type, 'beacon');
        }
    },

    'a frame of a network with a key keeps its name'() {
        const r = parse([
            '[1000050 ms] [INFO] [0x1000] PKT_TX dst=0xFFFF src=0x1000 type=0xC9 size=33 via=- seq=- slot=0 sf=1 t=1000050 res=ok',
            '[1000900 ms] [INFO] [0x1000] PKT_TX dst=0x1002 src=0x1000 type=0x99 size=30 via=0x1001 seq=4 slot=3 sf=1 t=1000900 res=ok',
        ].join('\n'));
        assert.deepStrictEqual(r.messages.map(m => m.typeName), ['SYNC_BEACON', 'DATA']);
        assert.strictEqual(r.messages[0].type, 'beacon');
    },

    'slot table rows without prefix continue the line above'() {
        const r = parse([
            '[1000000 ms] [DEBUG] [0x1000] SlotTable[16] NM=1000 hop=0:',
            '00|ST CT TX TX .. .. .. .. .. .. .. .. .. .. DR DR',
            '  TX:#2-3(self)',
            '[1000050 ms] [INFO] [0x1000] PKT_TX dst=0xFFFF src=0x1000 type=0x46 size=21',
        ].join('\n'));
        assert.deepStrictEqual(r.nodes, ['1000']);
        assert.strictEqual(r.messages.length, 1);
        assert.deepStrictEqual(r.timeRange, { start: 1000000, end: 1000050 });
    },

    'a transmission with a PKT_TX line is counted once'() {
        const r = parse([
            '[1000050 ms] [DEBUG] [0x1000] Transmitting message from 0x1000, hex: FF FF 00 10 46',
            '[1000050 ms] [INFO] [0x1000] PKT_TX dst=0xFFFF src=0x1000 type=0x46 size=21 via=- seq=- slot=0 sf=1 t=1000050 res=ok',
            '[1000107 ms] [INFO] [0x1001] *** RECEIVED MESSAGE: type 0x46 from 0x1000 to 0xFFFF (my state: 1, timestamp: 1000107) ***',
            '[1000107 ms] [INFO] [0x1001] PKT_RX src=0x1000 dst=0xFFFF type=0x46 size=21 rssi=-100.0 snr=0.0 via=- seq=- slot=0 sf=1 t=1000107 res=ok',
        ].join('\n'));
        assert.strictEqual(count(r.messages, 'transmitted'), 1);
        assert.strictEqual(count(r.messages, 'received'), 1);
        assert.strictEqual(r.messages[0].typeName, 'SYNC_BEACON');
    },

    'a capture without PKT lines still reads the earlier lines'() {
        const r = parse([
            '[23136916 ms] [DEBUG] [0x1001] Sending message to 0xFFFF, type: 0x46',
            '[23137016 ms] [INFO] [0x1002] *** RECEIVED MESSAGE: type 0x46 from 0x1001 to 0xFFFF (my state: 1, timestamp: 23137016) ***',
        ].join('\n'));
        assert.strictEqual(count(r.messages, 'transmitted'), 1);
        assert.strictEqual(count(r.messages, 'received'), 1);
    },

    'a file without timestamps keeps line numbers'() {
        const r = parse([
            '[INFO] [0x1000] Slot 0 transition: type=SYNC_BEACON_TX start=1000000 (new superframe)',
            '[INFO] [0x1000] Slot 1 transition: type=CONTROL_TX start=1000500',
        ].join('\n'));
        assert.deepStrictEqual(r.events.map(e => e.timestamp), [1, 2]);
        assert.deepStrictEqual(r.timeRange, { start: 1, end: 2 });
    },
};

let failed = 0;
for (const [name, check] of Object.entries(checks)) {
    try {
        check();
        console.log('ok    ' + name);
    } catch (error) {
        failed++;
        console.log('FAIL  ' + name + '\n      ' + String(error.message).split('\n').join('\n      '));
    }
}
console.log(failed === 0 ? `\n${Object.keys(checks).length} checks passed` : `\n${failed} check(s) failed`);
process.exit(failed === 0 ? 0 : 1);
