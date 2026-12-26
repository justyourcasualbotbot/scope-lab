/** Browser facilities the state layer uses, injectable for tests. */
export interface PageEnv {
  viewport(): { readonly width: number; readonly height: number };
  /** Each `on…` returns an unsubscribe function. */
  onResize(callback: () => void): () => void;
  /** The user touched the page: pointer, key, or wheel. */
  onActivity(callback: () => void): () => void;
  /** The page became visible or the network came back. */
  onWake(callback: () => void): () => void;
}

export interface KeyValueStorage {
  getItem(key: string): string | null;
  setItem(key: string, value: string): void;
  removeItem(key: string): void;
}

/** Runs `flush` once, later. Returns a cancel function. */
export type FrameScheduler = (flush: () => void) => () => void;

function listen(target: EventTarget | undefined, types: string[], callback: () => void) {
  for (const type of types) {
    target?.addEventListener(type, callback, { passive: true });
  }
  return () => {
    for (const type of types) {
      target?.removeEventListener(type, callback);
    }
  };
}

export function browserPageEnv(): PageEnv {
  const page = typeof window === "undefined" ? undefined : window;
  const doc = typeof document === "undefined" ? undefined : document;
  return {
    viewport: () => ({ width: page?.innerWidth ?? 1280, height: page?.innerHeight ?? 720 }),
    onResize: (callback) => listen(page, ["resize"], callback),
    onActivity: (callback) => listen(page, ["pointerdown", "keydown", "wheel"], callback),
    onWake(callback) {
      const offOnline = listen(page, ["online"], callback);
      const offVisible = listen(doc, ["visibilitychange"], () => {
        if (doc?.visibilityState === "visible") {
          callback();
        }
      });
      return () => {
        offOnline();
        offVisible();
      };
    },
  };
}

/** `localStorage`, or null when the browser blocks it. */
export function browserStorage(): KeyValueStorage | null {
  try {
    return typeof localStorage === "undefined" ? null : localStorage;
  } catch {
    return null;
  }
}

/** Animation frames do not run in hidden tabs, so nothing piles up there. */
export const animationFrameScheduler: FrameScheduler = (flush) => {
  if (typeof requestAnimationFrame === "undefined") {
    const timer = setTimeout(flush, 16);
    return () => clearTimeout(timer);
  }
  const handle = requestAnimationFrame(() => flush());
  return () => cancelAnimationFrame(handle);
};
