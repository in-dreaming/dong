// SPDX-License-Identifier: MIT
// Multi-module isolation fixture A: local listener/timer/rAF/fetch IDs start at 1.

import {
  Document,
  FetchResponse,
  UiEvent,
  registerApp,
} from "@dong/ui";

let gClicksA: i32 = 0;
let gTimersA: i32 = 0;
let gRafsA: i32 = 0;
let gFetchTagA: i32 = 0;
let gCapOrderA: i32 = 0;
let gSeqA: i32 = 0;

export function main(): i32 {
  registerApp((doc: Document): void => {
    doc.mustById("btn-a").on("click", (_ev: UiEvent): void => {
      gClicksA = gClicksA + 1;
    });
    doc.setTimeout((): void => {
      gTimersA = gTimersA + 1;
    }, 10.0);
    const rafId: u32 = doc.requestAnimationFrame((_ts: f64): void => {
      gRafsA = gRafsA + 1;
    });
    doc.cancelAnimationFrame(rafId);
    doc.fetch("a.txt", (res: FetchResponse): void => {
      if (res.ok && res.body === "FROM_A") {
        gFetchTagA = 1;
      } else {
        gFetchTagA = -1;
      }
    });

    // Also verify capture-phase listener fires before bubble listener
    const outer = doc.mustById("cap-outer");
    const inner = doc.mustById("cap-inner");
    outer.onCapture("click", (_ev: UiEvent): void => {
      gSeqA = gSeqA + 1;
      gCapOrderA = gCapOrderA * 10 + gSeqA;
    });
    inner.on("click", (_ev: UiEvent): void => {
      gSeqA = gSeqA + 1;
      gCapOrderA = gCapOrderA * 10 + gSeqA;
    });
    outer.on("click", (_ev: UiEvent): void => {
      gSeqA = gSeqA + 1;
      gCapOrderA = gCapOrderA * 10 + gSeqA;
    });
  });
  return 1;
}

export function getStateA(): i32 {
  return (gClicksA * 1000) + (gTimersA * 100) + (gRafsA * 10) + (gFetchTagA > 0 ? 1 : (gFetchTagA < 0 ? 9 : 0));
}

export function getCaptureOrderA(): i32 {
  return gCapOrderA;
}
