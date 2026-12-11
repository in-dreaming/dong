// SPDX-License-Identifier: MIT
// Regression test: Signal<T>, Computed<T>, unsubscribe, and fine-grained DOM reactivity.

import {
  Document,
  Signal,
  computedFrom,
  computedFrom2,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gBase: Signal<i32> | null = null;
let gBonus: Signal<i32> | null = null;

export function main(): i32 {
  let verified: i32 = 0;

  registerApp((doc: Document): void => {
    const base = new Signal<i32>(3);
    const bonus = new Signal<i32>(10);
    gBase = base;
    gBonus = bonus;

    const doubled = computedFrom<i32, i32>(base, (v: i32): i32 => v * 2);
    const sum = computedFrom2<i32, i32, i32>(base, bonus, (a: i32, b: i32): i32 => a + b);

    const baseEl = doc.mustById("sig-base");
    const dblEl = doc.mustById("sig-double");
    const sumEl = doc.mustById("sig-sum");
    const statusEl = doc.mustById("status");

    base.subscribe((v: i32): void => {
      baseEl.setText(`Base: ${v}`);
    });
    doubled.subscribe((v: i32): void => {
      dblEl.setText(`Double: ${v}`);
    });
    sum.subscribe((v: i32): void => {
      sumEl.setText(`Sum: ${v}`);
    });

    // Test unsubscribe stops further notifications
    let tempHits: i32 = 0;
    const unsub = base.subscribe((_v: i32): void => {
      tempHits = tempHits + 1;
    });
    unsub();
    base.set(7);

    if (tempHits === 1 && doubled.get() === 14 && sum.get() === 17) {
      verified = 1;
      statusEl.setText("PASS (base=7, double=14, sum=17, unsub ok)");
      statusEl.setStyle("color", "#4ade80");
    } else {
      statusEl.setText("FAIL");
      statusEl.setStyle("color", "#f87171");
    }
  });

  return verified;
}

export function stepSignal(delta: i32): i32 {
  const b = gBase;
  const bn = gBonus;
  if (b === null || bn === null) {
    return 0;
  }
  b.set(b.get() + delta);
  bn.set(bn.get() + 1);
  hostFlushCmds();
  return b.get();
}
