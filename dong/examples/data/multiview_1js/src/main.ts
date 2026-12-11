// SPDX-License-Identifier: MIT
// Multi-View Shared tsfg Script Demo: drives both "main" and "display" views from one ScriptEngine.

import {
  Document,
  UiEvent,
  getView,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gMainDoc: Document | null = null;
let gMsgCount: i32 = 0;

function updateDisplay(text: string): i32 {
  gMsgCount = gMsgCount + 1;
  const displayDoc = getView("display");
  if (displayDoc !== null) {
    const contentEl = displayDoc.getById("content");
    const counterEl = displayDoc.getById("counter");
    if (contentEl !== null) contentEl.setText(text);
    if (counterEl !== null) counterEl.setText(`Messages received: ${gMsgCount}`);
  }
  const mainDoc = gMainDoc;
  if (mainDoc !== null) {
    const statusEl = mainDoc.getById("status");
    if (statusEl !== null) statusEl.setText(`Sent: ${text}`);
  }
  return gMsgCount;
}

export function main(): i32 {
  registerApp((doc: Document): void => {
    gMainDoc = doc;

    doc.mustById("btn-hello").on("click", (_ev: UiEvent): void => {
      updateDisplay("Hello from the control panel!");
    });

    doc.mustById("btn-ping").on("click", (_ev: UiEvent): void => {
      updateDisplay(`Ping #${gMsgCount + 1} via shared tsfg engine`);
    });

    doc.mustById("btn-clear").on("click", (_ev: UiEvent): void => {
      const displayDoc = getView("display");
      if (displayDoc !== null) {
        const contentEl = displayDoc.getById("content");
        if (contentEl !== null) {
          contentEl.setText("Waiting for input from control panel...");
        }
      }
      doc.mustById("status").setText("Cleared.");
    });

    const msgInput = doc.mustById("msg-input");
    msgInput.on("input", (_ev: UiEvent): void => {
      const val: string = msgInput.getValue();
      if (val.length > 0) {
        updateDisplay(val);
      }
    });

    doc.mustById("status").setText("Shared tsfg module loaded. Both views connected.");
  });

  return 0;
}

export function sendDemoMessage(seq: i32): i32 {
  const n: i32 = updateDisplay(`Demo message #${seq}`);
  hostFlushCmds();
  return n;
}
