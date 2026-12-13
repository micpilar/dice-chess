import { createEngine, type Engine } from './wasmApi';

let enginePromise: Promise<Engine> | null = null;

self.onmessage = async (e: MessageEvent) => {
  const { id, state, rolls, timeMs, level } = e.data as {
    id: number;
    state: string;
    rolls: string;
    timeMs: number;
    level: number;
  };
  try {
    enginePromise ??= createEngine();
    const engine = await enginePromise;
    const res = engine.search(state, rolls, timeMs, level);
    self.postMessage({ id, move: res.move, score: res.score });
  } catch (err) {
    enginePromise = null;
    self.postMessage({ id, error: String(err) });
  }
};
