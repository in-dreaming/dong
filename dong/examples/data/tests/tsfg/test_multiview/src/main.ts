// SPDX-License-Identifier: MIT
// Regression test: Multi-View shared ScriptEngine cross-view DOM updates via getView("display").

import {
  Document,
  getView,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gPrimaryDoc: Document | null = null;
let gMessageCount: i32 = 0;
let gPrimaryFrames: i32 = 0;
let gDisplayFrames: i32 = 0;

export function main(): i32 {
  let linkedDisplay: i32 = 0;

  registerApp((doc: Document): void => {
    gPrimaryDoc = doc;
    doc.onFrame((_dtMs: f32): void => {
      gPrimaryFrames = gPrimaryFrames + 1;
    });
    const displayDoc = getView("display");
    if (displayDoc !== null) {
      linkedDisplay = 1;
      displayDoc.onFrame((_dtMs: f32): void => {
        gDisplayFrames = gDisplayFrames + 1;
      });
      const dStatus = displayDoc.getById("display-status");
      if (dStatus !== null) {
        dStatus.setText("Connected to Primary via Shared tsfg Engine");
      }
      doc.mustById("primary-status").setText("PASS: Linked to display view");
    } else {
      doc.mustById("primary-status").setText("Primary view ready (single-view mode)");
    }
  });

  return linkedDisplay;
}

export function getFrameCounts(): i32 {
  return gPrimaryFrames * 1000 + gDisplayFrames;
}

export function broadcastMessage(seq: i32): i32 {
  gMessageCount = gMessageCount + 1;
  const pDoc = gPrimaryDoc;
  if (pDoc !== null) {
    const pEl = pDoc.getById("primary-status");
    if (pEl !== null) {
      pEl.setText(`Sent broadcast #${seq} (total=${gMessageCount})`);
    }
  }
  const dDoc = getView("display");
  if (dDoc !== null) {
    const dEl = dDoc.getById("display-status");
    if (dEl !== null) {
      dEl.setText(`Received broadcast #${seq} (total=${gMessageCount})`);
    }
  }
  hostFlushCmds();
  return gMessageCount;
}
