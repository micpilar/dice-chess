import createModule from '../public/wasm/ai.js';
import { fileURLToPath } from 'node:url';
import path from 'node:path';

const wasmDir = path.dirname(fileURLToPath(import.meta.url)) + '/../public/wasm/';
const mod = await createModule({
  locateFile: (p, prefix) => (p.endsWith('.wasm') ? wasmDir + 'ai.wasm' : prefix + p),
});

function call(fnName, ...args) {
  const ptrs = [];
  const alloc = (s) => {
    const len = s.length + 1; // all engine strings are ASCII
    const ptr = mod._malloc(len);
    mod.stringToUTF8(s, ptr, len);
    ptrs.push(ptr);
    return ptr;
  };
  const cArgs = args.map((a) => (typeof a === 'string' ? alloc(a) : a));
  const retPtr = mod[fnName](...cArgs);
  const out = mod.UTF8ToString(retPtr);
  mod._dice_free_string(retPtr);
  ptrs.forEach((p) => mod._free(p));
  return out;
}

const START = 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -';
const t0 = Date.now();
const moves = call('_dice_legal_moves', START, 'n');
console.log('knight moves:', moves);
const search = call('_dice_search', START, 'nqn', 500, 1);
console.log('search nqn:', search, `(${Date.now() - t0}ms)`);
const kingCap = call('_dice_search', '4k3/3Q4/8/8/8/8/8/4K3 w - -', 'qqq', 500, 2);
console.log('king capture search:', kingCap);
const applied = call('_dice_apply_move', START, 'g1f3');
console.log('apply g1f3:', applied);
const ev = call('_dice_evaluate', START);
console.log('evaluate start:', ev);
const anStart = Number(call('_dice_analyse', START, 'nqn'));
const anKnight = Number(call('_dice_analyse', '4k3/8/8/8/8/8/2n5/4K3 w - -', 'ppp'));
const anBare = Number(call('_dice_analyse', '4k3/8/8/8/8/8/8/4K3 w - -', 'ppp'));
console.log('analyse start:', anStart, 'knight-on-c2:', anKnight, 'bare:', anBare);

let fail = 0;
const ok = (c, n) => { console.log((c ? 'PASS ' : 'FAIL ') + n); if (!c) fail++; };
ok(moves.split(' ').includes('g1f3'), 'wasm legal moves include g1f3');
ok(search.startsWith('g1f3') || search.startsWith('b1c3'), 'wasm search returns legal knight move');
ok(kingCap.startsWith('d7e8'), 'wasm search captures king');
ok(applied.startsWith('rnbqkbnr/pppppppp/8/8/8/5N2/PPPPPPPP/RNBQKB1R'), 'wasm apply updates board');
ok(ev === '0' || /^-?\d+$/.test(ev), 'wasm evaluate returns number');
ok(Number.isFinite(anStart) && Math.abs(anStart) < 1200, 'wasm analyse start near equality');
ok(anKnight < anBare - 500 && anKnight < -800, 'wasm analyse penalises hanging King');
// Regression: analyse on a busy middlegame position hits its internal deadline
// and throws TimeoutExc in C++. Without WASM exception support that aborted
// the whole module instance (later legal_moves calls then failed and the UI
// skipped every move). Repeated calls must all return finite scores.
const BUSY = 'r1bqkb1r/pppp1ppp/2n2n2/4p3/2B1P3/5N2/PPPP1PPP/RNBQK2R w KQkq -';
let busyOk = true;
for (let i = 0; i < 5; i++) {
  const v = Number(call('_dice_analyse', BUSY, 'qpn'));
  if (!Number.isFinite(v)) busyOk = false;
  const legalAfter = call('_dice_legal_moves', BUSY, 'n');
  if (!legalAfter.includes('g1f3') && !legalAfter.includes('b1c3')) busyOk = false;
}
ok(busyOk, 'wasm analyse on busy position never aborts the instance (deadline path)');
console.log(fail ? `FAILURES ${fail}` : 'ALL PASS');
process.exit(fail ? 1 : 0);
