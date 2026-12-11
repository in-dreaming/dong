// SPDX-License-Identifier: MIT
// Fine-grained reactive Signal<T> and derived signal helpers for @dong/ui.

class SignalSubscriber<T> {
  id: u32;
  active: bool;
  callback: (val: T) => void;

  constructor(id: u32, callback: (val: T) => void) {
    this.id = id;
    this.active = true;
    this.callback = callback;
  }
}

export class Signal<T> {
  private value: T;
  private subs: SignalSubscriber<T>[];
  private nextSubId: u32;
  private notifyingDepth: u32;
  private dirtyCount: u32;

  constructor(initial: T) {
    this.value = initial;
    this.subs = [];
    this.nextSubId = 1;
    this.notifyingDepth = 0;
    this.dirtyCount = 0;
  }

  private compact(): void {
    if (this.dirtyCount === 0 || this.notifyingDepth > 0) {
      return;
    }
    const len: u32 = toU32(this.subs.length);
    let writeIdx: u32 = 0;
    for (let i: u32 = 0; i < len; i = i + 1) {
      const sub: SignalSubscriber<T> = this.subs[i];
      if (sub.active) {
        if (writeIdx !== i) {
          this.subs[writeIdx] = sub;
        }
        writeIdx = writeIdx + 1;
      }
    }
    while (toU32(this.subs.length) > writeIdx) {
      this.subs.pop();
    }
    this.dirtyCount = 0;
  }

  get(): T {
    return this.value;
  }

  peek(): T {
    return this.value;
  }

  set(next: T): void {
    if (next === this.value) {
      return;
    }
    this.value = next;
    this.notify();
  }

  forceSet(next: T): void {
    this.value = next;
    this.notify();
  }

  update(updater: (prev: T) => T): void {
    this.set(updater(this.value));
  }

  notify(): void {
    const current: T = this.value;
    this.notifyingDepth = this.notifyingDepth + 1;
    try {
      const len: u32 = toU32(this.subs.length);
      for (let i: u32 = 0; i < len; i = i + 1) {
        const sub: SignalSubscriber<T> = this.subs[i];
        if (sub.active) {
          sub.callback(current);
        }
      }
    } finally {
      this.notifyingDepth = this.notifyingDepth - 1;
      this.compact();
    }
  }

  subscribe(callback: (val: T) => void): () => void {
    const id: u32 = this.nextSubId;
    this.nextSubId = this.nextSubId + 1;
    const entry = new SignalSubscriber<T>(id, callback);
    this.subs.push(entry);
    callback(this.value);
    return (): void => {
      if (entry.active) {
        entry.active = false;
        this.dirtyCount = this.dirtyCount + 1;
        this.compact();
      }
    };
  }

  subscribeLazy(callback: (val: T) => void): () => void {
    const id: u32 = this.nextSubId;
    this.nextSubId = this.nextSubId + 1;
    const entry = new SignalSubscriber<T>(id, callback);
    this.subs.push(entry);
    return (): void => {
      if (entry.active) {
        entry.active = false;
        this.dirtyCount = this.dirtyCount + 1;
        this.compact();
      }
    };
  }

  subscriberCount(): u32 {
    let count: u32 = 0;
    const len: u32 = toU32(this.subs.length);
    for (let i: u32 = 0; i < len; i = i + 1) {
      if (this.subs[i].active) {
        count = count + 1;
      }
    }
    return count;
  }
}

export class Computed<T> {
  private inner: Signal<T>;
  private disposeFns: (() => void)[];

  constructor(initial: T) {
    this.inner = new Signal<T>(initial);
    this.disposeFns = [];
  }

  get(): T {
    return this.inner.get();
  }

  subscribe(callback: (val: T) => void): () => void {
    return this.inner.subscribe(callback);
  }

  subscribeLazy(callback: (val: T) => void): () => void {
    return this.inner.subscribeLazy(callback);
  }

  _setComputed(next: T): void {
    this.inner.set(next);
  }

  _addDisposer(fn: () => void): void {
    this.disposeFns.push(fn);
  }

  dispose(): void {
    const len: u32 = toU32(this.disposeFns.length);
    for (let i: u32 = 0; i < len; i = i + 1) {
      this.disposeFns[i]();
    }
    this.disposeFns = [];
  }
}

export function computedFrom<A, R>(source: Signal<A>, compute: (a: A) => R): Computed<R> {
  const c = new Computed<R>(compute(source.get()));
  const unsub = source.subscribeLazy((val: A): void => {
    c._setComputed(compute(val));
  });
  c._addDisposer(unsub);
  return c;
}

export function computedFrom2<A, B, R>(
  srcA: Signal<A>,
  srcB: Signal<B>,
  compute: (a: A, b: B) => R,
): Computed<R> {
  const c = new Computed<R>(compute(srcA.get(), srcB.get()));
  const unsubA = srcA.subscribeLazy((_a: A): void => {
    c._setComputed(compute(srcA.get(), srcB.get()));
  });
  const unsubB = srcB.subscribeLazy((_b: B): void => {
    c._setComputed(compute(srcA.get(), srcB.get()));
  });
  c._addDisposer(unsubA);
  c._addDisposer(unsubB);
  return c;
}
