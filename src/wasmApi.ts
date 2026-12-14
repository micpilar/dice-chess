// Loader + typed wrapper for the Emscripten module (public/wasm/ai.js).
// The glue is loaded at runtime (not bundled) so Vite never has to parse it,
// and the .wasm is located relative to this script (works at any base path).

export class Engine {
  constructor(private mod: any) {}

  private call(fn: string, ...args: (string | number)[]): string {
    const ptrs: number[] = [];
    const alloc = (s: string): number => {
      const len = s.length + 1; // all engine strings are ASCII
      const ptr = this.mod._malloc(len);
      this.mod.stringToUTF8(s, ptr, len);
      ptrs.push(ptr);
      return ptr;
    };
    const cArgs = args.map((a) => (typeof a === 'string' ? alloc(a) : a));
    const retPtr = this.mod[fn](...cArgs);
    // Passing maxBytesToRead bypasses Emscripten's pointer-keyed string cache:
    // we free every returned string, and a cached entry would serve stale
    // contents if malloc later reuses the same address for a new string.
    const out: string = this.mod.UTF8ToString(retPtr, 1 << 20);
    this.mod._dice_free_string(retPtr);
    ptrs.forEach((p) => this.mod._free(p));
    return out;
  }

  legalMoves(state: string, rollPiece: string): string[] {
    const r = this.call('_dice_legal_moves', state, rollPiece);
    return r ? r.split(' ').filter(Boolean) : [];
  }

  applyMove(state: string, move: string): { state: string; captured: string } {
    const r = this.call('_dice_apply_move', state, move);
    const t = r.split(' ');
    return { state: t.slice(0, 4).join(' '), captured: t[4] ?? '-' };
  }

  search(state: string, rolls: string, timeMs: number, level: number): { move: string; score: number } {
    const r = this.call('_dice_search', state, rolls, Math.round(timeMs), level);
    const parts = r.split(' ');
    return { move: parts[0] ?? 'skip', score: parseInt(parts[1] ?? '0', 10) || 0 };
  }

  evaluate(state: string): number {
    return parseInt(this.call('_dice_evaluate', state), 10) || 0;
  }

  analyse(state: string, remainingRolls: string): number {
    return parseInt(this.call('_dice_analyse', state, remainingRolls), 10) || 0;
  }
}

let enginePromise: Promise<Engine> | null = null;

/** Drop the cached instance (e.g. after a WASM abort) so the next createEngine() builds a fresh one. */
export function resetEngineCache(): void {
  enginePromise = null;
}

export function createEngine(): Promise<Engine> {
  if (!enginePromise) {
    enginePromise = (async () => {
      const glueUrl = new URL('../wasm/ai.js', import.meta.url).href;
      const wasmUrl = new URL('../wasm/ai.wasm', import.meta.url).href;
      const glue: any = await import(/* @vite-ignore */ glueUrl);
      const createModule = glue.default ?? glue;
      const mod = await createModule({
        locateFile: (path: string, prefix: string) =>
          path.endsWith('.wasm') ? wasmUrl : prefix + path,
      });
      return new Engine(mod);
    })();
    enginePromise.catch(() => {
      enginePromise = null;
    });
  }
  return enginePromise;
}
