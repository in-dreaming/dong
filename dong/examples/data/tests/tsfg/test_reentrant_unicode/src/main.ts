// SPDX-License-Identifier: MIT
// Regression test: synchronous reentrant CMD_DOM_ACTION_CLICK, event stack isolation,
// CJK + emoji UTF-8 round-trip ("你好🚀Dong"), preventDefault/stopPropagation,
// Signal<T> subscriber compaction, lowercase tagName parity, and subtree removal.

import {
  Document,
  Signal,
  UiEvent,
  emitHostEvent,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

const UNICODE_SAMPLE: string = "你好🚀Dong";

let gDoc: Document | null = null;
let gAClicks: i32 = 0;
let gBClicks: i32 = 0;
let gOuterTargetOk: i32 = 0;
let gOuterPreventedOk: i32 = 0;
let gInnerTargetOk: i32 = 0;
let gInnerNotPreventedOk: i32 = 0;
let gPostReentrantWork: i32 = 0;
let gParentStopClicks: i32 = 0;
let gChildStopClicks: i32 = 0;
let gTagNameLowerOk: i32 = 0;
let gSignalCompactOk: i32 = 0;
let gSubtreeChildClicks: i32 = 0;

export function main(): i32 {
  registerApp((doc: Document): void => {
    gDoc = doc;

    const btnA = doc.mustById("btn-a");
    const btnB = doc.mustById("btn-b");
    const parentBox = doc.mustById("parent-box");
    const btnStop = doc.mustById("btn-stop");
    const label = doc.mustById("unicode-label");
    const input = doc.mustById("unicode-input");

    btnA.on("click", (ev: UiEvent): void => {
      gAClicks = gAClicks + 1;
      if (gAClicks > 4) {
        return;
      }
      const outerTarget: u64 = ev.targetId;
      ev.preventDefault();
      btnB.click();
      // Force synchronous flush inside A's click listener to exercise reentrant
      // CMD_DOM_ACTION_CLICK dispatch in AOT (and queue cleanly in VM).
      hostFlushCmds();
      if (ev.targetId === outerTarget && ev.targetId === btnA.nodeId) {
        gOuterTargetOk = 1;
      }
      if (ev.defaultPrevented) {
        gOuterPreventedOk = 1;
      }
      // Exercise post-reentry loop to confirm tsfg_module_call preserved outer fuel & depth budget
      let postSum: i32 = 0;
      for (let k: i32 = 1; k <= 10; k = k + 1) {
        postSum = postSum + k;
      }
      gPostReentrantWork = postSum;
    });

    btnB.on("click", (ev: UiEvent): void => {
      gBClicks = gBClicks + 1;
      if (ev.targetId === btnB.nodeId) {
        gInnerTargetOk = 1;
      }
      if (!ev.defaultPrevented) {
        gInnerNotPreventedOk = 1;
      }
      label.setText(UNICODE_SAMPLE);
    });

    parentBox.on("click", (_ev: UiEvent): void => {
      gParentStopClicks = gParentStopClicks + 1;
    });

    btnStop.on("click", (ev: UiEvent): void => {
      gChildStopClicks = gChildStopClicks + 1;
      ev.preventDefault();
      ev.stopPropagation();
    });

    // Lowercase tagName parity between VM and AOT
    const probeEl = doc.createElement("DIV");
    gTagNameLowerOk = probeEl.tagName() === "div" ? 1 : 0;

    // Signal<T> subscriber compaction on unsubscribe
    const sig = new Signal<i32>(1);
    for (let i: i32 = 0; i < 100; i = i + 1) {
      const unsub = sig.subscribe((_v: i32): void => {});
      unsub();
    }
    let liveHits: i32 = 0;
    const keep = sig.subscribeLazy((_v: i32): void => {
      liveHits = liveHits + 1;
    });
    sig.set(2);
    const activeBefore: u32 = sig.subscriberCount();
    keep();
    const activeAfter: u32 = sig.subscriberCount();
    if (liveHits === 1 && activeBefore === 1 && activeAfter === 0) {
      gSignalCompactOk = 1;
    }

    // Write CJK + emoji UTF-8 sample to both text node and input value
    label.setText(UNICODE_SAMPLE);
    input.setValue(UNICODE_SAMPLE);

    // Attach listener to subtree child before subtree removal test
    const subChild = doc.getById("sub-child");
    if (subChild !== null) {
      subChild.on("click", (_ev: UiEvent): void => {
        gSubtreeChildClicks = gSubtreeChildClicks + 1;
      });
    }

    doc.mustById("status").setText("Initialized: " + UNICODE_SAMPLE);
  });
  return 1;
}

export function triggerReentrantClick(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return -1;
  }
  doc.mustById("btn-a").click();
  hostFlushCmds();
  return 1;
}

export function getReentrantResult(): i32 {
  if (
    gAClicks === 1 &&
    gBClicks === 1 &&
    gOuterTargetOk === 1 &&
    gOuterPreventedOk === 1 &&
    gInnerTargetOk === 1 &&
    gInnerNotPreventedOk === 1 &&
    gPostReentrantWork === 55
  ) {
    return 1;
  }
  return -(
    gAClicks * 10000 +
    gBClicks * 1000 +
    gOuterTargetOk * 100 +
    gOuterPreventedOk * 10 +
    gInnerTargetOk
  );
}

export function triggerStopPropagation(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return -1;
  }
  doc.mustById("btn-stop").click();
  hostFlushCmds();
  return 1;
}

export function getStopPropagationResult(): i32 {
  if (gChildStopClicks === 1 && gParentStopClicks === 0) {
    return 1;
  }
  return -(gChildStopClicks * 100 + gParentStopClicks);
}

export function verifyUnicodeAndParity(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return -1;
  }
  const label = doc.mustById("unicode-label");
  const input = doc.mustById("unicode-input");
  const labelOk: i32 = label.getText() === UNICODE_SAMPLE ? 1 : 0;
  const inputOk: i32 = input.getValue() === UNICODE_SAMPLE ? 1 : 0;
  let mask: i32 = 0;
  if (labelOk === 1) mask = mask | 1;
  if (inputOk === 1) mask = mask | 2;
  if (gTagNameLowerOk === 1) mask = mask | 4;
  if (gSignalCompactOk === 1) mask = mask | 8;
  return mask;
}

export function testSubtreeRemoval(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return -1;
  }
  const subParent = doc.getById("sub-parent");
  if (subParent !== null) {
    subParent.remove();
  }
  const host = doc.mustById("subtree-host");
  host.setInnerHTML("<div id=\"temp-sub\"><span id=\"temp-leaf\">Temp</span></div>");
  hostFlushCmds();
  host.setInnerHTML("");
  hostFlushCmds();
  return gSubtreeChildClicks === 0 ? 1 : -2;
}

export function triggerHostEvent(): i32 {
  emitHostEvent("open_3d_gallery", "ok");
  return 1;
}
