// SPDX-License-Identifier: MIT
// Regression test: setTimeout, clearTimeout, setInterval, clearInterval, and requestAnimationFrame.

import {
  Document,
  registerApp,
} from "@dong/ui";

let gRafFrames: i32 = 0;
let gTimeoutFired: bool = false;
let gIntervalTicks: i32 = 0;

export function main(): i32 {
  registerApp((doc: Document): void => {
    const rafEl = doc.mustById("raf-count");
    const timeoutEl = doc.mustById("timeout-state");
    const intervalEl = doc.mustById("interval-count");
    const statusEl = doc.mustById("status");

    const updateStatus = (): void => {
      if (gRafFrames > 0 && gTimeoutFired && gIntervalTicks > 0) {
        statusEl.setText("PASS (rAF + setTimeout + setInterval active)");
      }
    };

    // Schedule and immediately cancel a dummy timeout to verify clearTimeout
    const cancelledId: u32 = doc.setTimeout((): void => {
      statusEl.setText("FAIL: cancelled timeout fired");
    }, 1.0);
    doc.clearTimeout(cancelledId);

    doc.setTimeout((): void => {
      gTimeoutFired = true;
      timeoutEl.setText("Timeout: fired");
      updateStatus();
    }, 10.0);

    let intervalId: u32 = 0;
    intervalId = doc.setInterval((): void => {
      gIntervalTicks = gIntervalTicks + 1;
      intervalEl.setText(`Interval ticks: ${gIntervalTicks}`);
      updateStatus();
      if (gIntervalTicks >= 3) {
        doc.clearInterval(intervalId);
      }
    }, 15.0);

    const onRaf = (_tsMs: f64): void => {
      gRafFrames = gRafFrames + 1;
      rafEl.setText(`rAF frames: ${gRafFrames}`);
      updateStatus();
      if (gRafFrames < 5) {
        doc.requestAnimationFrame(onRaf);
      }
    };
    doc.requestAnimationFrame(onRaf);
  });

  return 0;
}

export function getTimerSummary(): i32 {
  return gRafFrames * 100 + gIntervalTicks * 10 + (gTimeoutFired ? 1 : 0);
}
