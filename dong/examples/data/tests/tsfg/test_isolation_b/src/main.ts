// SPDX-License-Identifier: MIT
// Multi-module isolation fixture B: local listener/timer/rAF/fetch IDs ALSO start at 1.

import {
  Document,
  FetchResponse,
  UiEvent,
  registerApp,
} from "@dong/ui";

let gClicksB: i32 = 0;
let gTimersB: i32 = 0;
let gRafsB: i32 = 0;
let gFetchTagB: i32 = 0;

export function main(): i32 {
  registerApp((doc: Document): void => {
    doc.mustById("btn-b").on("click", (_ev: UiEvent): void => {
      gClicksB = gClicksB + 1;
    });
    doc.setTimeout((): void => {
      gTimersB = gTimersB + 1;
    }, 40.0);
    doc.requestAnimationFrame((_ts: f64): void => {
      gRafsB = gRafsB + 1;
    });
    doc.fetch("b.txt", (res: FetchResponse): void => {
      if (res.ok && res.body === "FROM_B") {
        gFetchTagB = 1;
      } else {
        gFetchTagB = -1;
      }
    });
  });
  return 1;
}

export function getStateB(): i32 {
  return (gClicksB * 1000) + (gTimersB * 100) + (gRafsB * 10) + (gFetchTagB > 0 ? 1 : (gFetchTagB < 0 ? 9 : 0));
}
