import './style.css';
import { createEngine, resetEngineCache, type Engine } from './wasmApi';

type Color = 'w' | 'b';
type PieceType = 'p' | 'n' | 'b' | 'r' | 'q' | 'k';
type Mode = 'ai' | 'local';
type Phase = 'loading' | 'rolling' | 'human' | 'ai' | 'busy' | 'over';
type StrengthId = 'casual' | 'strong' | 'maximum';

const START = 'rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -';
const PIECE_NAMES: Record<PieceType, string> = {
  p: 'Pawn', n: 'Knight', b: 'Bishop', r: 'Rook', q: 'Queen', k: 'King',
};
const PIECE_VALUES: Record<string, number> = { p: 1, n: 3, b: 3, r: 5, q: 9, k: 0 };
const STRENGTHS: Record<StrengthId, { level: number; msPerTurn: number; label: string }> = {
  casual: { level: 0, msPerTurn: 300, label: 'Casual' },
  strong: { level: 1, msPerTurn: 1500, label: 'Strong' },
  maximum: { level: 2, msPerTurn: 4000, label: 'Maximum' },
};
const SUBMOVE_FRACTIONS = [0.5, 0.3, 0.2];

const $ = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;
const boardEl = $('board');
const boardWrap = $('boardWrap');
const piecesEl = $('pieces');
const promoPicker = $('promoPicker');
const diceRow = $('diceRow');
const statusTitle = $('statusTitle');
const statusText = $('statusText');
const diceTurnLabel = $('diceTurnLabel');
const skipBtn = $('skipBtn') as HTMLButtonElement;
const moveListEl = $('moveList');
const playerTop = $('playerTop');
const playerBottom = $('playerBottom');
const evalFill = $('evalFill');
const evalLabel = $('evalLabel');
const gameOverModal = $('gameOverModal');

function pieceImg(color: Color, type: string): string {
  return `${import.meta.env.BASE_URL}pieces/cburnett/${color}${type.toUpperCase()}.svg`;
}
function sqName(sq: number): string {
  return 'abcdefgh'[sq % 8] + String(Math.floor(sq / 8) + 1);
}
function parseSqName(name: string): number {
  return (name.charCodeAt(1) - 49) * 8 + (name.charCodeAt(0) - 97);
}
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
const randType = (): PieceType => ('pnbrqk'[Math.floor(Math.random() * 6)] as PieceType);

// ---------- position helpers (board parsing only; all rules live in WASM) ----------
function parseBoard(state: string): Map<number, string> {
  const map = new Map<number, string>();
  const board = state.split(' ')[0];
  let rank = 7, file = 0;
  for (const ch of board) {
    if (ch === '/') { rank--; file = 0; }
    else if (ch >= '1' && ch <= '8') { file += Number(ch); }
    else { map.set(rank * 8 + file, ch); file++; }
  }
  return map;
}
const stateSide = (state: string): Color => (state.split(' ')[1] === 'b' ? 'b' : 'w');
function setStateSide(state: string, color: Color): string {
  const t = state.split(' ');
  t[1] = color;
  return t.join(' ');
}
const opp = (c: Color): Color => (c === 'w' ? 'b' : 'w');
const pieceColor = (fenChar: string): Color => (fenChar === fenChar.toUpperCase() ? 'w' : 'b');
const pieceTypeOf = (fenChar: string): PieceType => fenChar.toLowerCase() as PieceType;

function squareAttacked(board: Map<number, string>, sq: number, by: Color): boolean {
  const f = sq % 8, r = Math.floor(sq / 8);
  // pawns: a white pawn attacks from one rank below the target, black from above
  const pawnChar = by === 'w' ? 'P' : 'p';
  const pr = by === 'w' ? r - 1 : r + 1;
  for (const df of [-1, 1]) {
    const pf = f + df;
    if (pf >= 0 && pf < 8 && pr >= 0 && pr < 8 && board.get(pr * 8 + pf) === pawnChar) return true;
  }
  const knightChar = by === 'w' ? 'N' : 'n';
  for (const [df, dr] of [[1,2],[2,1],[2,-1],[1,-2],[-1,-2],[-2,-1],[-2,1],[-1,2]] as const) {
    const nf = f + df, nr = r + dr;
    if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8 && board.get(nr * 8 + nf) === knightChar) return true;
  }
  const kingChar = by === 'w' ? 'K' : 'k';
  for (let df = -1; df <= 1; df++) for (let dr = -1; dr <= 1; dr++) {
    if (!df && !dr) continue;
    const nf = f + df, nr = r + dr;
    if (nf >= 0 && nf < 8 && nr >= 0 && nr < 8 && board.get(nr * 8 + nf) === kingChar) return true;
  }
  const rays: [number, number, string][] = [
    [1, 1, 'BQ'], [1, -1, 'BQ'], [-1, 1, 'BQ'], [-1, -1, 'BQ'],
    [1, 0, 'RQ'], [-1, 0, 'RQ'], [0, 1, 'RQ'], [0, -1, 'RQ'],
  ];
  for (const [df, dr, kinds] of rays) {
    let nf = f + df, nr = r + dr;
    while (nf >= 0 && nf < 8 && nr >= 0 && nr < 8) {
      const p = board.get(nr * 8 + nf);
      if (p) {
        if (pieceColor(p) === by && kinds.includes(p.toUpperCase())) return true;
        break;
      }
      nf += df; nr += dr;
    }
  }
  return false;
}

// ---------- sound (tiny synth, no assets) ----------
let soundOn = true;
let audioCtx: AudioContext | null = null;
function tone(freq: number, dur: number, type: OscillatorType, gain = 0.05, delay = 0) {
  if (!soundOn) return;
  try {
    audioCtx ??= new AudioContext();
    if (audioCtx.state === 'suspended') void audioCtx.resume();
    const t = audioCtx.currentTime + delay;
    const osc = audioCtx.createOscillator();
    const g = audioCtx.createGain();
    osc.type = type;
    osc.frequency.value = freq;
    g.gain.setValueAtTime(gain, t);
    g.gain.exponentialRampToValueAtTime(0.0001, t + dur);
    osc.connect(g).connect(audioCtx.destination);
    osc.start(t); osc.stop(t + dur);
  } catch { /* audio unavailable */ }
}
const sndMove = () => tone(520, 0.07, 'sine', 0.06);
const sndCapture = () => { tone(220, 0.12, 'triangle', 0.09); tone(140, 0.16, 'sine', 0.07, 0.03); };
const sndDice = () => { tone(900, 0.05, 'square', 0.025); tone(1100, 0.05, 'square', 0.025, 0.18); tone(750, 0.07, 'square', 0.03, 0.38); };
const sndEnd = () => { tone(523, 0.16, 'sine', 0.06); tone(659, 0.16, 'sine', 0.06, 0.14); tone(784, 0.28, 'sine', 0.065, 0.28); };

// ---------- game state ----------
let engine: Engine | null = null;
let enginePromise: Promise<Engine> | null = null;

let state = START;
let mode: Mode = 'ai';
let playerColor: Color = 'w';
let strength: StrengthId = 'strong';
let orientation: Color = 'w';
let phase: Phase = 'loading';
let gameOver = false;
let winner: Color | null = null;
let resignText = '';

let rolls: PieceType[] = ['p', 'n', 'b'];
let subIdx = 0;
let skipped: boolean[] = [false, false, false];
let currentMoves: string[] = [];
let selectedSq: number | null = null;
let lastFrom = -1, lastTo = -1;
let turnNum = 1;
let rows: { w: string[]; b: string[] }[] = [];
let capturedByWhite: PieceType[] = []; // black pieces captured by White
let capturedByBlack: PieceType[] = []; // white pieces captured by Black
let flowToken = 0;
let pendingPromo: { candidates: string[]; from: number; to: number } | null = null;

const turnSide = (): Color => stateSide(state);
const isAiTurn = () => mode === 'ai' && turnSide() !== playerColor;
const humanTurn = () => phase === 'human' && !gameOver;

// ---------- geometry / orientation ----------
const visCol = (sq: number) => { const f = sq % 8; return orientation === 'w' ? f : 7 - f; };
const visRow = (sq: number) => { const r = Math.floor(sq / 8); return orientation === 'w' ? 7 - r : r; };
function sqFromClient(x: number, y: number): number | null {
  const rect = boardWrap.getBoundingClientRect();
  const cx = x - rect.left, cy = y - rect.top;
  if (cx < 0 || cy < 0 || cx >= rect.width || cy >= rect.height) return null;
  const vc = Math.floor((cx / rect.width) * 8);
  const vr = Math.floor((cy / rect.height) * 8);
  const file = orientation === 'w' ? vc : 7 - vc;
  const rank = orientation === 'w' ? 7 - vr : vr;
  return rank * 8 + file;
}

// ---------- board rendering ----------
function buildBoardSquares() {
  boardEl.innerHTML = '';
  for (let vr = 0; vr < 8; vr++) {
    for (let vc = 0; vc < 8; vc++) {
      const file = orientation === 'w' ? vc : 7 - vc;
      const rank = orientation === 'w' ? 7 - vr : vr;
      const sq = rank * 8 + file;
      const light = (file + rank) % 2 === 1;
      const div = document.createElement('div');
      div.className = `sq ${light ? 'light on-dark' : 'dark on-light'}`;
      div.dataset.sq = String(sq);
      if (vc === 0) {
        const c = document.createElement('span');
        c.className = 'coord-rank';
        c.textContent = String(rank + 1);
        div.appendChild(c);
      }
      if (vr === 7) {
        const c = document.createElement('span');
        c.className = 'coord-file';
        c.textContent = 'abcdefgh'[file];
        div.appendChild(c);
      }
      boardEl.appendChild(div);
    }
  }
}

interface AnimPiece { fen: string; from: number; to: number; }
function renderPieces(st: string, opts?: { hide?: number[]; anim?: AnimPiece[] }) {
  const hide = new Set(opts?.hide ?? []);
  const board = parseBoard(st);
  piecesEl.innerHTML = '';
  const mk = (fen: string, sq: number, cls = ''): HTMLDivElement => {
    const el = document.createElement('div');
    el.className = `piece ${cls}`;
    el.dataset.sq = String(sq);
    el.style.transform = `translate(${visCol(sq) * 100}%, ${visRow(sq) * 100}%)`;
    const img = document.createElement('img');
    img.src = pieceImg(pieceColor(fen), pieceTypeOf(fen));
    img.alt = '';
    img.draggable = false;
    el.appendChild(img);
    return el;
  };
  for (const [sq, fen] of board) {
    if (hide.has(sq)) continue;
    piecesEl.appendChild(mk(fen, sq));
  }
  for (const a of opts?.anim ?? []) {
    const el = mk(a.fen, a.from, 'animating');
    piecesEl.appendChild(el);
    void el.offsetWidth;
    requestAnimationFrame(() => requestAnimationFrame(() => {
      el.style.transform = `translate(${visCol(a.to) * 100}%, ${visRow(a.to) * 100}%)`;
    }));
  }
  applyHighlights();
}

function squareEl(sq: number): Element | null {
  return boardEl.querySelector(`.sq[data-sq="${sq}"]`);
}
function applyHighlights() {
  boardEl.querySelectorAll('.sq').forEach((el) => el.classList.remove('last', 'sel', 'dest', 'destcap', 'kingdanger'));
  if (lastFrom >= 0) squareEl(lastFrom)?.classList.add('last');
  if (lastTo >= 0) squareEl(lastTo)?.classList.add('last');
  if (selectedSq != null) {
    squareEl(selectedSq)?.classList.add('sel');
    const board = parseBoard(state);
    for (const m of currentMoves) {
      const from = parseSqName(m.slice(0, 2));
      if (from !== selectedSq) continue;
      const to = parseSqName(m.slice(2, 4));
      const el = squareEl(to);
      if (!el) continue;
      const captures = board.has(to) || (pieceTypeOf(board.get(from) ?? 'p') === 'p' && (to % 8) !== (from % 8));
      el.classList.add(captures ? 'destcap' : 'dest');
    }
  }
  // tint the side-to-move's King if it is attacked (check is legal here, but worth flagging)
  const board = parseBoard(state);
  const kChar = turnSide() === 'w' ? 'K' : 'k';
  for (const [sq, fen] of board) {
    if (fen === kChar && squareAttacked(board, sq, opp(turnSide()))) {
      squareEl(sq)?.classList.add('kingdanger');
    }
  }
}

// ---------- player bars / captured ----------
function materialDiff(board: Map<number, string>): number {
  let d = 0;
  for (const fen of board.values()) {
    const v = PIECE_VALUES[fen.toLowerCase()] ?? 0;
    d += pieceColor(fen) === 'w' ? v : -v;
  }
  return d;
}
function playerBarHtml(color: Color): string {
  let name = color === 'w' ? 'White' : 'Black';
  let sub = color === 'w' ? 'White player' : 'Black player';
  if (mode === 'ai') {
    if (color === playerColor) { name = 'You'; sub = color === 'w' ? 'White' : 'Black'; }
    else { name = 'Computer'; sub = `${STRENGTHS[strength].label} engine`; }
  }
  const captured = (color === 'w' ? capturedByWhite : capturedByBlack)
    .slice()
    .sort((a, b) => PIECE_VALUES[b] - PIECE_VALUES[a]);
  const tray = captured.map((t) => `<img src="${pieceImg(opp(color), t)}" alt="" />`).join('');
  const diff = materialDiff(parseBoard(state));
  const myDiff = color === 'w' ? diff : -diff;
  const diffHtml = myDiff > 0 ? `<span class="material-diff">+${myDiff}</span>` : '';
  const avatarCls = color === 'w' ? 'player-avatar white' : 'player-avatar';
  const thinking = mode === 'ai' && color !== playerColor && phase === 'ai';
  return `
    <div class="${avatarCls}"><img src="${pieceImg(color, 'n')}" alt="" /></div>
    <span class="player-name">${name}</span>
    <span class="player-sub">${sub}</span>
    <div class="captured-tray">${tray}${diffHtml}</div>
    <div class="thinking-dots ${thinking ? 'on' : ''}"><span></span><span></span><span></span></div>`;
}
function renderPlayerBars() {
  const bottom = orientation;
  playerBottom.innerHTML = playerBarHtml(bottom);
  playerTop.innerHTML = playerBarHtml(opp(bottom));
}

// ---------- status & dice ----------
function sideName(c: Color): string {
  if (mode === 'ai') return c === playerColor ? 'Your' : "Computer's";
  return c === 'w' ? "White's" : "Black's";
}
function setStatus(html: string) {
  statusText.innerHTML = html;
}
function renderDice(color: Color) {
  diceRow.innerHTML = '';
  rolls.forEach((t, i) => {
    const die = document.createElement('div');
    die.className = `die ${color === 'b' ? 'black-die' : ''}`;
    die.dataset.idx = String(i);
    die.innerHTML = `<span class="die-num">${i + 1}</span><img src="${pieceImg(color, t)}" alt="${PIECE_NAMES[t]}" />`;
    diceRow.appendChild(die);
  });
  diceTurnLabel.textContent = `${sideName(color)} dice`;
}
function updateDiceState() {
  diceRow.querySelectorAll<HTMLElement>('.die').forEach((die, i) => {
    die.classList.toggle('current', i === subIdx && phase !== 'over' && !gameOver);
    die.classList.toggle('done', i < subIdx && !skipped[i]);
    die.classList.toggle('skipped', !!skipped[i]);
  });
}
async function rollDiceAnimation(color: Color, token: number) {
  const dice = [...diceRow.querySelectorAll<HTMLElement>('.die')];
  const finals = rolls.slice();
  const durations = [520, 730, 940];
  sndDice();
  const jobs = dice.map((die, i) => new Promise<void>((resolve) => {
    const img = die.querySelector('img') as HTMLImageElement;
    die.classList.add('rolling');
    const iv = window.setInterval(() => {
      const t = randType();
      img.src = pieceImg(color, t);
    }, 70);
    window.setTimeout(() => {
      window.clearInterval(iv);
      img.src = pieceImg(color, finals[i]);
      img.alt = PIECE_NAMES[finals[i]];
      die.classList.remove('rolling');
      die.classList.add('landed');
      window.setTimeout(() => die.classList.remove('landed'), 420);
      resolve();
    }, durations[i]);
  }));
  await Promise.all(jobs);
  if (token !== flowToken) return;
}
function rollNameHtml(type: PieceType): string {
  return `<span class="roll-name">${PIECE_NAMES[type]}</span>`;
}

// ---------- move list ----------
function renderMoveList() {
  if (!rows.length) {
    moveListEl.innerHTML = '<div class="move-empty">No moves yet — White rolls first.</div>';
    return;
  }
  moveListEl.innerHTML = rows.map((row, i) => `
    <div class="move-row">
      <span class="move-num">${i + 1}.</span>
      <span class="move-cell">${row.w.join(' <span class="sub">·</span> ')}</span>
      <span class="move-cell">${row.b.join(' <span class="sub">·</span> ')}</span>
    </div>`).join('');
  moveListEl.scrollTop = moveListEl.scrollHeight;
}

// ---------- eval bar ----------
// Uses the expectimax analysis (dice_analyse) rather than the raw static
// eval: it averages over sampled opponent/next turns, so it doesn't flip by
// thousands of centipawns whenever a piece-type gain/loss changes a King
// attack. The displayed value is additionally smoothed (EMA) across
// sub-moves, with a faster response to genuinely large swings (captures,
// King attacks) than to jitter.
let displayedEval = 0;
function updateEvalBar() {
  if (!engine) return;
  try {
    const remaining = gameOver ? '' : rolls.slice(subIdx + 1).join('');
    const target = engine.analyse(state, remaining);
    const diff = Math.abs(target - displayedEval);
    const alpha = diff > 2500 ? 0.7 : 0.35;
    displayedEval += (target - displayedEval) * alpha;
    const clamped = Math.max(-1600, Math.min(1600, displayedEval));
    const pct = 50 + 50 * (2 / (1 + Math.exp(-clamped / 450)) - 1);
    evalFill.style.height = `${Math.max(1.5, Math.min(98.5, pct)).toFixed(1)}%`;
    const pawns = Math.max(-9.9, Math.min(9.9, displayedEval / 100));
    evalLabel.textContent = `${pawns > 0 ? '+' : ''}${pawns.toFixed(1)}${Math.abs(displayedEval) > 990 ? '+' : ''}`;
    evalLabel.title = `Analysis ${target} cp (White perspective)`;
  } catch {
    // Keep previous bar, but replace the engine so later moves are unaffected.
    void reloadEngine().catch(() => {});
  }
}

// ---------- notation ----------
function buildNotation(uci: string, board: Map<number, string>): string {
  const from = parseSqName(uci.slice(0, 2));
  const to = parseSqName(uci.slice(2, 4));
  const piece = board.get(from) ?? '';
  const type = pieceTypeOf(piece);
  const dest = sqName(to);
  const isCapture = board.has(to) || (type === 'p' && to % 8 !== from % 8);
  let n = '';
  if (type === 'k' && Math.abs((to % 8) - 4) === 2) {
    n = to % 8 === 6 ? 'O-O' : 'O-O-O';
  } else if (type === 'p') {
    n = isCapture ? `${'abcdefgh'[from % 8]}x${dest}` : dest;
    if (uci.length > 4) n += `=${uci[4].toUpperCase()}`;
  } else {
    n = `${type.toUpperCase()}${isCapture ? 'x' : ''}${dest}`;
  }
  return n;
}

// ---------- AI worker client ----------
let aiWorker: Worker | null = null;
let aiWorkerFailed = false;
let aiReqId = 0;
const aiPending = new Map<number, { resolve: (r: { move: string; score: number }) => void; reject: (e: unknown) => void }>();

function aiSearch(stateStr: string, remainingRolls: string, timeMs: number, level: number): Promise<{ move: string; score: number }> {
  if (aiWorkerFailed) {
    // synchronous fallback on the main thread (UI pauses, but the game continues)
    if (!engine) return Promise.reject(new Error('engine not loaded'));
    return Promise.resolve(engine.search(stateStr, remainingRolls, timeMs, level));
  }
  try {
    aiWorker ??= new Worker(new URL('./aiWorker.ts', import.meta.url), { type: 'module' });
    aiWorker.onmessage = (e: MessageEvent) => {
      const { id, move, score, error } = e.data;
      const p = aiPending.get(id);
      if (!p) return;
      aiPending.delete(id);
      if (error) p.reject(new Error(error));
      else p.resolve({ move, score });
    };
    aiWorker.onerror = () => { aiWorkerFailed = true; };
    const id = ++aiReqId;
    return new Promise((resolve, reject) => {
      aiPending.set(id, { resolve, reject });
      aiWorker!.postMessage({ id, state: stateStr, rolls: remainingRolls, timeMs, level });
    });
  } catch {
    aiWorkerFailed = true;
    if (!engine) return Promise.reject(new Error('engine not loaded'));
    return Promise.resolve(engine.search(stateStr, remainingRolls, timeMs, level));
  }
}

// ---------- engine access ----------
async function ensureEngine(): Promise<Engine> {
  enginePromise ??= createEngine();
  engine = await enginePromise;
  return engine;
}
/** Replace a dead/aborted WASM instance with a fresh one. */
async function reloadEngine(): Promise<Engine> {
  engine = null;
  enginePromise = null;
  resetEngineCache();
  return ensureEngine();
}
function legalMoves(roll: PieceType): string[] {
  if (!engine) return [];
  return engine.legalMoves(state, roll);
}

// ---------- flow ----------
async function executeMove(uci: string, opts: { animate: boolean }): Promise<void> {
  const token = flowToken;
  const from = parseSqName(uci.slice(0, 2));
  const to = parseSqName(uci.slice(2, 4));
  const boardBefore = parseBoard(state);
  const piece = boardBefore.get(from) ?? '';
  const moverSide = turnSide();
  const notation = buildNotation(uci, boardBefore);
  const isCastle = pieceTypeOf(piece) === 'k' && Math.abs((to % 8) - 4) === 2;

  const res = engine!.applyMove(state, uci);
  const captured = res.captured;
  state = res.state;
  lastFrom = from; lastTo = to;
  selectedSq = null;
  pendingPromo = null;
  promoPicker.hidden = true;

  if (captured !== '-') {
    const ct = captured.toLowerCase() as PieceType;
    if (moverSide === 'w') capturedByWhite.push(ct);
    else capturedByBlack.push(ct);
  }

  // animation descriptors
  const anim: AnimPiece[] = [];
  const hide: number[] = [];
  if (opts.animate) {
    anim.push({ fen: piece, from, to });
    hide.push(to);
    if (isCastle) {
      const rank = Math.floor(from / 8);
      const rookFrom = to % 8 === 6 ? rank * 8 + 7 : rank * 8 + 0;
      const rookTo = to % 8 === 6 ? rank * 8 + 5 : rank * 8 + 3;
      const rookFen = boardBefore.get(rookFrom);
      if (rookFen) { anim.push({ fen: rookFen, from: rookFrom, to: rookTo }); hide.push(rookTo); }
    }
    renderPieces(state, { hide, anim });
    await sleep(250);
    if (token !== flowToken) return;
  }
  renderPieces(state);

  if (captured === 'K' || captured === 'k') {
    sndCapture();
  } else if (captured !== '-') {
    sndCapture();
  } else {
    sndMove();
  }

  let note = notation;
  if (captured === 'K' || captured === 'k') note += ' ×K';
  const row = (rows[turnNum - 1] ??= { w: [], b: [] });
  row[moverSide].push(note);
  renderMoveList();
  renderPlayerBars();
  updateEvalBar();

  if (captured === 'K' || captured === 'k') {
    gameOver = true;
    winner = moverSide;
    phase = 'over';
    skipBtn.hidden = true;
    statusTitle.textContent = `${winner === 'w' ? 'White' : 'Black'} wins`;
    setStatus(`The ${winner === 'w' ? 'Black' : 'White'} King was captured.`);
    sndEnd();
    await sleep(750);
    if (token !== flowToken) return;
    showGameOver(`${winner === 'w' ? 'White' : 'Black'} wins`, 'by capturing the King');
    return;
  }
  advanceSubmove();
}

function advanceSubmove() {
  selectedSq = null;
  currentMoves = [];
  pendingPromo = null;
  promoPicker.hidden = true;
  skipBtn.hidden = true;
  subIdx++;
  if (subIdx >= 3) {
    endTurn();
  } else {
    void nextSubmove();
  }
}

function endTurn() {
  const finished = turnSide();
  state = setStateSide(state, opp(finished));
  if (finished === 'b') turnNum++;
  selectedSq = null;
  currentMoves = [];
  renderPieces(state);
  renderPlayerBars();
  void startTurn();
}

async function startTurn() {
  if (gameOver) return;
  const token = flowToken;
  phase = 'rolling';
  const side = turnSide();
  rolls = [randType(), randType(), randType()];
  subIdx = 0;
  skipped = [false, false, false];
  selectedSq = null;
  currentMoves = [];
  renderDice(side);
  renderPlayerBars();
  statusTitle.textContent = `${sideName(side)} turn`;
  setStatus('Rolling the dice…');
  updateDiceState();
  await rollDiceAnimation(side, token);
  if (token !== flowToken || gameOver) return;
  await nextSubmove();
}

async function nextSubmove() {
  if (gameOver) return;
  const token = flowToken;
  const mySub = subIdx;
  const side = turnSide();
  const roll = rolls[subIdx];
  phase = 'busy';
  skipBtn.hidden = true;
  updateDiceState();

  let moves: string[] = [];
  try {
    await ensureEngine();
    if (token !== flowToken) return;
    moves = legalMoves(roll);
  } catch {
    // A dead/aborted WASM instance must never masquerade as "no legal moves"
    // (that would skip every sub-move forever). Reload the engine, retry once.
    try {
      await reloadEngine();
      if (token !== flowToken) return;
      moves = legalMoves(roll);
    } catch (err) {
      console.error('engine failed even after reload:', err);
      moves = [];
    }
  }
  currentMoves = moves;
  applyHighlights();

  if (!moves.length) {
    skipped[subIdx] = true;
    updateDiceState();
    statusTitle.textContent = `${sideName(side)} turn`;
    setStatus(`No ${rollNameHtml(roll)} move available — sub-move ${subIdx + 1} of 3 skipped.`);
    phase = 'busy';
    if (!isAiTurn()) skipBtn.hidden = false;
    await sleep(isAiTurn() ? 800 : 2000);
    if (token !== flowToken || subIdx !== mySub || gameOver) return;
    advanceSubmove();
    return;
  }

  if (isAiTurn()) {
    phase = 'ai';
    renderPlayerBars();
    statusTitle.textContent = `${sideName(side)} turn`;
    setStatus(`Computer is thinking — ${rollNameHtml(roll)} (${subIdx + 1} of 3)…`);
    await sleep(420);
    if (token !== flowToken || gameOver) return;
    const preset = STRENGTHS[strength];
    const budget = Math.max(60, Math.round(preset.msPerTurn * SUBMOVE_FRACTIONS[subIdx]));
    let result: { move: string; score: number };
    try {
      result = await aiSearch(state, rolls.slice(subIdx).join(''), budget, preset.level);
    } catch {
      // absolute fallback: first legal move
      result = { move: moves[0], score: 0 };
    }
    if (token !== flowToken || gameOver) return;
    phase = 'busy';
    renderPlayerBars();
    if (result.move === 'skip' || !moves.includes(result.move)) {
      // engine said skip / unexpected move: advance safely
      skipped[subIdx] = true;
      advanceSubmove();
      return;
    }
    setStatus(`Computer plays ${rollNameHtml(roll)} (${subIdx + 1} of 3).`);
    await executeMove(result.move, { animate: true });
  } else {
    phase = 'human';
    statusTitle.textContent = `${sideName(side)} turn`;
    setStatus(`Move ${subIdx + 1} of 3 — play a ${rollNameHtml(roll)}.` +
      (moves.length ? '' : ''));
    renderPlayerBars();
  }
}

skipBtn.addEventListener('click', () => {
  if (phase === 'busy' && currentMoves.length === 0 && !gameOver) {
    // only meaningful while waiting on an unplayable roll
    if (!skipBtn.hidden) advanceSubmove();
  }
});

// ---------- input: click-to-move + drag & drop ----------
interface DragState {
  sq: number;
  el: HTMLDivElement | null;
  startX: number;
  startY: number;
  active: boolean;
  pointerId: number;
}
let drag: DragState | null = null;

function pieceElAt(sq: number): HTMLDivElement | null {
  return piecesEl.querySelector<HTMLDivElement>(`.piece[data-sq="${sq}"]`);
}

function selectSq(sq: number | null) {
  selectedSq = sq;
  if (sq != null) {
    const el = pieceElAt(sq);
    el?.classList.add('sel-piece');
  }
  applyHighlights();
}

function attemptMove(from: number, to: number, animate: boolean): boolean {
  const prefix = sqName(from) + sqName(to);
  const candidates = currentMoves.filter((m) => m.startsWith(prefix));
  if (!candidates.length) return false;
  if (candidates[0].length > 4) {
    // promotion move — needs a choice
    pendingPromo = { candidates, from, to };
    renderPieces(state);
    showPromoPicker(candidates, to);
    return true;
  }
  selectedSq = null;
  phase = 'busy';
  void executeMove(candidates[0], { animate });
  return true;
}

function showPromoPicker(candidates: string[], to: number) {
  const color: Color = pieceColor(parseBoard(state).get(to - (turnSide() === 'w' ? 8 : -8)) ?? (turnSide() === 'w' ? 'P' : 'p'));
  const order = ['q', 'n', 'r', 'b'];
  const sorted = candidates.slice().sort((a, b) => order.indexOf(a[4]) - order.indexOf(b[4]));
  promoPicker.innerHTML = '';
  for (const cand of sorted) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.setAttribute('aria-label', `Promote to ${PIECE_NAMES[cand[4] as PieceType]}`);
    const img = document.createElement('img');
    img.src = pieceImg(color, cand[4]);
    img.alt = '';
    img.draggable = false;
    btn.appendChild(img);
    btn.addEventListener('pointerdown', (e) => e.stopPropagation());
    btn.addEventListener('click', (e) => {
      e.stopPropagation();
      promoPicker.hidden = true;
      pendingPromo = null;
      selectedSq = null;
      phase = 'busy';
      void executeMove(cand, { animate: true });
    });
    promoPicker.appendChild(btn);
  }
  const vc = visCol(to);
  const vr = visRow(to);
  promoPicker.style.left = `${vc * 12.5}%`;
  promoPicker.style.top = vr === 0 ? '0%' : '50%';
  promoPicker.hidden = false;
}

boardWrap.addEventListener('pointerdown', (e: PointerEvent) => {
  if (pendingPromo) {
    pendingPromo = null;
    promoPicker.hidden = true;
    renderPieces(state);
    return;
  }
  if (!humanTurn()) return;
  const sq = sqFromClient(e.clientX, e.clientY);
  if (sq == null) return;
  // click on a highlighted destination with a piece already selected
  if (selectedSq != null && sq !== selectedSq) {
    const isDest = currentMoves.some((m) => parseSqName(m.slice(0, 2)) === selectedSq && parseSqName(m.slice(2, 4)) === sq);
    if (isDest) {
      attemptMove(selectedSq, sq, true);
      return;
    }
  }
  const board = parseBoard(state);
  const fen = board.get(sq);
  const roll = rolls[subIdx];
  if (fen && pieceColor(fen) === turnSide() && pieceTypeOf(fen) === roll) {
    selectSq(sq);
    const el = pieceElAt(sq);
    drag = { sq, el, startX: e.clientX, startY: e.clientY, active: false, pointerId: e.pointerId };
    if (el) boardWrap.setPointerCapture(e.pointerId);
  } else {
    selectSq(null);
  }
});

boardWrap.addEventListener('pointermove', (e: PointerEvent) => {
  if (!drag || e.pointerId !== drag.pointerId || !drag.el) return;
  const dx = e.clientX - drag.startX, dy = e.clientY - drag.startY;
  if (!drag.active && Math.hypot(dx, dy) < 5) return;
  drag.active = true;
  const rect = boardWrap.getBoundingClientRect();
  const sqSize = rect.width / 8;
  drag.el.classList.add('dragging');
  drag.el.style.transform = `translate(${e.clientX - rect.left - sqSize / 2}px, ${e.clientY - rect.top - sqSize / 2}px)`;
});

function endDrag(e: PointerEvent, cancelled: boolean) {
  if (!drag || e.pointerId !== drag.pointerId) return;
  const wasActive = drag.active;
  const fromSq = drag.sq;
  drag = null;
  if (cancelled || !wasActive) {
    if (wasActive || cancelled) renderPieces(state);
    selectSq(fromSq);
    return;
  }
  const toSq = sqFromClient(e.clientX, e.clientY);
  if (toSq == null || toSq === fromSq || !attemptMove(fromSq, toSq, false)) {
    renderPieces(state);
    if (toSq != null && toSq !== fromSq) {
      // dropped on an invalid square: keep selection where it was
      selectSq(fromSq);
    }
  }
}
boardWrap.addEventListener('pointerup', (e) => endDrag(e, false));
boardWrap.addEventListener('pointercancel', (e) => endDrag(e, true));
boardWrap.addEventListener('contextmenu', (e) => e.preventDefault());

// ---------- controls ----------
function showGameOver(title: string, byText: string) {
  $('gameOverTitle').textContent = resignText ? `${winner === 'w' ? 'White' : 'Black'} wins` : title;
  $('gameOverText').textContent = resignText
    ? 'The game was resigned.'
    : `${byText.charAt(0).toUpperCase() + byText.slice(1)} — the King was captured.`;
  const kingImg = $('gameOverKing') as HTMLImageElement;
  if (winner) kingImg.src = pieceImg(winner, 'k');
  gameOverModal.hidden = false;
}
$('closeModalBtn').addEventListener('click', () => { gameOverModal.hidden = true; });
$('playAgainBtn').addEventListener('click', () => newGame());

function resign() {
  if (gameOver) return;
  const loser: Color = mode === 'ai' ? playerColor : turnSide();
  winner = opp(loser);
  gameOver = true;
  phase = 'over';
  flowToken++;
  skipBtn.hidden = true;
  promoPicker.hidden = true;
  pendingPromo = null;
  const loserName = mode === 'ai' ? 'You resigned' : `${loser === 'w' ? 'White' : 'Black'} resigned`;
  resignText = `${loserName} — ${winner === 'w' ? 'White' : 'Black'} wins`;
  statusTitle.textContent = `${winner === 'w' ? 'White' : 'Black'} wins`;
  setStatus(resignText + '.');
  renderPlayerBars();
  sndEnd();
  showGameOver('', '');
}
$('resignBtn').addEventListener('click', resign);
$('flipBtn').addEventListener('click', () => {
  orientation = opp(orientation);
  buildBoardSquares();
  renderPieces(state);
  renderPlayerBars();
});
$('soundBtn').addEventListener('click', (e) => {
  soundOn = !soundOn;
  (e.currentTarget as HTMLElement).classList.toggle('muted', !soundOn);
  if (soundOn) sndMove();
});

// ---------- masthead buttons ----------
const rulesModal = $('rulesModal');
function openRules(sectionId?: string) {
  rulesModal.hidden = false;
  const scrollEl = $('rulesScroll');
  if (sectionId) {
    const target = document.getElementById(sectionId);
    if (target) {
      // both offsetTops share the same offsetParent, so their difference is
      // the section's position inside the scroll container
      scrollEl.scrollTop = Math.max(0, target.offsetTop - scrollEl.offsetTop - 10);
      document.querySelectorAll('.rules-section.flash').forEach((el) => el.classList.remove('flash'));
      target.classList.add('flash');
      window.setTimeout(() => target.classList.remove('flash'), 1600);
    }
  } else {
    scrollEl.scrollTop = 0;
  }
}
function closeRules() {
  rulesModal.hidden = true;
}
$('diceVariantBtn').addEventListener('click', () => openRules('rulesDice'));
$('captureKingBtn').addEventListener('click', () => openRules('rulesKing'));
$('playNavBtn').addEventListener('click', () => {
  document.querySelector('.board-area')?.scrollIntoView({ behavior: 'smooth', block: 'center' });
});
$('closeRulesBtn').addEventListener('click', closeRules);
rulesModal.addEventListener('click', (e) => {
  if (e.target === rulesModal) closeRules();
});
document.addEventListener('keydown', (e) => {
  if (e.key === 'Escape' && !rulesModal.hidden) closeRules();
});

const modeAiBtn = $('modeAiBtn') as HTMLButtonElement;
const modeLocalBtn = $('modeLocalBtn') as HTMLButtonElement;
const aiOptions = $('aiOptions');
const colorSel = $('colorSel') as HTMLSelectElement;
const strengthSel = $('strengthSel') as HTMLSelectElement;

function setMode(m: Mode, restart: boolean) {
  mode = m;
  modeAiBtn.classList.toggle('active', m === 'ai');
  modeLocalBtn.classList.toggle('active', m === 'local');
  aiOptions.classList.toggle('hidden', m !== 'ai');
  if (restart) newGame();
}
modeAiBtn.addEventListener('click', () => { if (mode !== 'ai') setMode('ai', true); });
modeLocalBtn.addEventListener('click', () => { if (mode !== 'local') setMode('local', true); });
colorSel.addEventListener('change', () => {
  playerColor = colorSel.value === 'b' ? 'b' : 'w';
  newGame();
});
strengthSel.addEventListener('change', () => {
  strength = strengthSel.value as StrengthId;
  renderPlayerBars();
});
$('newGameBtn').addEventListener('click', () => newGame());

function newGame() {
  flowToken++;
  gameOverModal.hidden = true;
  resignText = '';
  state = START;
  gameOver = false;
  winner = null;
  phase = 'loading';
  turnNum = 1;
  rows = [];
  capturedByWhite = [];
  capturedByBlack = [];
  lastFrom = -1; lastTo = -1;
  selectedSq = null;
  currentMoves = [];
  pendingPromo = null;
  promoPicker.hidden = true;
  skipBtn.hidden = true;
  drag = null;
  orientation = mode === 'ai' ? playerColor : 'w';
  buildBoardSquares();
  renderPieces(state);
  renderMoveList();
  renderPlayerBars();
  evalFill.style.height = '50%';
  evalLabel.textContent = '0.0';
  displayedEval = 0;
  statusTitle.textContent = 'White to move';
  setStatus('Rolling dice…');
  void startTurn();
}

// ---------- init ----------
buildBoardSquares();
renderPieces(state);
renderMoveList();
renderPlayerBars();
renderDice('w');
updateDiceState();

const engineStatusEl = $('engineStatus');
const engineStatusText = $('engineStatusText');
void (async () => {
  try {
    await ensureEngine();
    engineStatusEl.classList.add('ready');
    engineStatusText.textContent = 'engine ready';
    // engine is up: (re)start so legal-move queries never race the load
    newGame();
  } catch {
    engineStatusEl.classList.add('failed');
    engineStatusText.textContent = 'engine failed to load';
    setStatus('The WASM engine failed to load. Check your connection and reload the page.');
  }
})();
