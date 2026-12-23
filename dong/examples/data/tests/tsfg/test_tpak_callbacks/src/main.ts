// SPDX-License-Identifier: MIT
// Base module for .tpak live-patch redirection of __dong_on_event and __dong_on_timer.

import {
  Document,
  UiEvent,
  emitHostEvent,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gDoc: Document | null = null;
let gBaseClicks: i32 = 0;
let gBaseTimers: i32 = 0;

export function main(): i32 {
  registerApp((doc: Document): void => {
    gDoc = doc;
    doc.mustById("tpak-btn").on("click", (_ev: UiEvent): void => {
      gBaseClicks = gBaseClicks + 1;
      emitHostEvent("tpak_cb", "event_base");
    });
  });
  return 1;
}

export function scheduleTestTimer(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return 0;
  }
  doc.setTimeout((): void => {
    gBaseTimers = gBaseTimers + 1;
    emitHostEvent("tpak_cb", "timer_base");
  }, 5.0);
  hostFlushCmds();
  return 1;
}

export function getBaseCounts(): i32 {
  return gBaseClicks * 100 + gBaseTimers;
}
