// SPDX-License-Identifier: MIT
// Regression test: Lexical closure event listeners & stateful DOM updates.

import {
  Document,
  UiEvent,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gApplyDelta: ((delta: i32) => i32) | null = null;

export function main(): i32 {
  registerApp((doc: Document): void => {
    let total: i32 = 0;
    let clicks: i32 = 0;

    const resultEl = doc.mustById("result");
    const logEl = doc.mustById("log");

    const applyDelta = (delta: i32): i32 => {
      total = total + delta;
      clicks = clicks + 1;
      resultEl.setText(`Total: ${total}`);
      logEl.setText(`Clicks: ${clicks}`);
      return total;
    };
    gApplyDelta = applyDelta;

    doc.mustById("btn-a").on("click", (_ev: UiEvent): void => {
      applyDelta(5);
    });
    doc.mustById("btn-b").on("click", (_ev: UiEvent): void => {
      applyDelta(10);
    });
    doc.mustById("btn-reset").on("click", (_ev: UiEvent): void => {
      total = 0;
      clicks = 0;
      resultEl.setText("Total: 0");
      logEl.setText("Clicks: 0");
    });
  });

  return 0;
}

export function triggerAction(delta: i32): i32 {
  const fnRef = gApplyDelta;
  if (fnRef === null) {
    return 0;
  }
  const out: i32 = fnRef(delta);
  hostFlushCmds();
  return out;
}
