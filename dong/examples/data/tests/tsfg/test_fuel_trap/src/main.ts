// SPDX-License-Identifier: MIT
// Regression test: Semantic Fuel trap (TSFG_TRAP_FUEL) on infinite loop & post-trap host recovery.

import {
  Document,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gDoc: Document | null = null;
let gAliveTicks: i32 = 0;

export function main(): i32 {
  registerApp((doc: Document): void => {
    gDoc = doc;
    doc.mustById("phase").setText("Phase: Initialized");
    doc.mustById("status").setText("Ready for Fuel Trap Test");
  });
  return 0;
}

/** Intentionally exceeds semantic fuel budget to trigger TSFG_TRAP_FUEL. */
export function triggerInfiniteLoop(): i32 {
  let acc: i32 = 0;
  while (true) {
    acc = acc + 1;
    if (acc === -1) {
      break;
    }
  }
  return acc;
}

/** Intentionally accesses out-of-bounds array index to trigger TSFG_TRAP_BOUNDS (4). */
export function triggerBoundsTrap(): i32 {
  const arr: i32[] = [11, 22, 33];
  return arr[99];
}

/** Called after triggerInfiniteLoop traps to verify the host & VM/AOT engine stayed alive. */
export function verifyPostTrapRecovery(): i32 {
  gAliveTicks = gAliveTicks + 1;
  const doc = gDoc;
  if (doc !== null) {
    doc.mustById("phase").setText("Phase: Post-Trap Recovery");
    doc.mustById("status").setText(`PASS: Host Survived Trap (ticks=${gAliveTicks})`);
    hostFlushCmds();
  }
  return gAliveTicks;
}

/** Schedules a one-shot timer that triggers TSFG_TRAP_BOUNDS inside __dong_on_timer. */
export function scheduleBoundsTrapTimer(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return 0;
  }
  doc.setTimeout((): void => {
    const arr: i32[] = [1, 2];
    const _v: i32 = arr[42];
    if (_v === 0) {
      gAliveTicks = gAliveTicks + 1;
    }
  }, 5.0);
  hostFlushCmds();
  return 1;
}

/** Registers a click listener on #phase that triggers TSFG_TRAP_BOUNDS inside __dong_on_event. */
export function bindBoundsTrapClick(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return 0;
  }
  doc.mustById("phase").on("click", (_ev): void => {
    const arr: i32[] = [3, 4];
    const _v: i32 = arr[77];
    if (_v === 0) {
      gAliveTicks = gAliveTicks + 1;
    }
  });
  hostFlushCmds();
  return 1;
}
