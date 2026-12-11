// SPDX-License-Identifier: MIT
// Flagship Example 1: Reactive Counter using @dong/ui Signals & Lexical Closures.

import {
  Document,
  Signal,
  UiEvent,
  computedFrom,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gCount: Signal<i32> | null = null;

export function main(): i32 {
  registerApp((doc: Document): void => {
    const count = new Signal<i32>(0);
    gCount = count;

    const status = computedFrom<i32, string>(count, (v: i32): string => {
      if (v > 0) return "State: Positive";
      if (v < 0) return "State: Negative";
      return "State: Neutral";
    });

    const label = doc.mustById("count-label");
    const statusEl = doc.mustById("count-status");

    count.subscribe((val: i32): void => {
      label.setText(`${val}`);
      label.setStyle("color", val >= 0 ? "#27ae60" : "#e74c3c");
    });

    status.subscribe((text: string): void => {
      statusEl.setText(text);
    });

    doc.mustById("btn-inc").on("click", (_ev: UiEvent): void => {
      count.set(count.get() + 1);
    });

    doc.mustById("btn-dec").on("click", (_ev: UiEvent): void => {
      count.set(count.get() - 1);
    });

    doc.mustById("btn-reset").on("click", (_ev: UiEvent): void => {
      count.set(0);
    });
  });
  return 0;
}

export function stepCounter(delta: i32): i32 {
  const sig = gCount;
  if (sig === null) {
    return 0;
  }
  const next: i32 = sig.get() + delta;
  sig.set(next);
  hostFlushCmds();
  return next;
}

export function resetCounter(): i32 {
  const sig = gCount;
  if (sig === null) {
    return 0;
  }
  sig.set(0);
  hostFlushCmds();
  return 0;
}
