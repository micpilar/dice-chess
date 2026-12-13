# Dice Chess

Roll three dice, move in the exact order rolled, capture the King.

At the start of each turn three dice roll random pieces — Pawn, Knight,
Bishop, Rook, Queen, King (duplicates allowed). You then make three moves
**in the exact rolled order**: the same piece may move more than once, and
different pieces of the same type may move. If a rolled piece has no legal
move, that sub-move is skipped.

Check doesn't matter in this variant — the game is won by **capturing the
King**. Castling is a King move and may be played regardless of check,
en passant works as usual on any Pawn sub-move while the window is open,
and promotion is your choice.

Play locally with a friend (2-player hotseat) or against the built-in
engine at Casual / Strong / Maximum strength.

## Tech

- **Engine**: C++ (`cpp/engine.cpp`) — pseudo-legal movegen for the
  capture-the-King ruleset, expectimax search over sampled opponent dice,
  compiled to WebAssembly with Emscripten. The same sources build natively
  for tests.
- **UI**: Vite + TypeScript, Lichess-style dark theme with a wood4 board,
  click-to-move and drag-and-drop, animated dice.
- The search runs in a Web Worker; the WASM module is the single source of
  truth for the rules (the UI asks it for legal moves and applies moves
  through it).

## Development

Prerequisites: Node 20+, a C++ compiler, and Emscripten
([emsdk](https://emscripten.org/docs/getting_started/downloads.html)).

```bash
npm install
source ~/emsdk/emsdk_env.sh   # or wherever you installed emsdk
make wasm                     # build public/wasm/ai.js + ai.wasm
make test                     # native C++ engine tests
node tests/wasm_test.mjs      # WASM integration test
npm run dev                   # dev server
npm run build                 # typecheck + production build into dist/
```

## Deployment

Pushing to `main` triggers `.github/workflows/deploy.yml`, which builds the
WASM module and the site and deploys to GitHub Pages:
<https://micpilar.github.io/dice-chess/>

To enable Pages manually instead: repo **Settings → Pages → Build and
deployment → Source: GitHub Actions**.

## Credits

Piece SVGs are the cburnett set from the Lichess project
([lichess-org/lila](https://github.com/lichess-org/lila), vendored into
`public/pieces/cburnett/`). Board styling follows the Lichess wood4 theme.
