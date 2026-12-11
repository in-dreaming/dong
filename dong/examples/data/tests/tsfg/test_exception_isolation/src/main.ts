// SPDX-License-Identifier: MIT
// Regression test: Caught try/catch Error + uncaught managed Error isolation across ABI boundary.

import {
  Document,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gDoc: Document | null = null;
let gRecoveryCalls: i32 = 0;

export function main(): i32 {
  let caughtMsg: string = "none";

  try {
    throw new Error("internal managed error caught cleanly");
  } catch (e: unknown) {
    if (e instanceof Error) {
      caughtMsg = e.message;
    } else {
      caughtMsg = "unknown";
    }
  }

  registerApp((doc: Document): void => {
    gDoc = doc;
    doc.mustById("caught").setText(`Caught: ${caughtMsg}`);
    doc.mustById("status").setText("Ready for Uncaught Exception Test");
  });

  return caughtMsg === "internal managed error caught cleanly" ? 1 : 0;
}

/** Intentionally throws an uncaught managed Error to verify ScriptEngine isolates it safely. */
export function throwUncaught(): i32 {
  throw new Error("intentional uncaught managed exception from tsfg");
}

/** Called after throwUncaught() to verify the host continues executing and rendering cleanly. */
export function verifyPostExceptionRecovery(): i32 {
  gRecoveryCalls = gRecoveryCalls + 1;
  const doc = gDoc;
  if (doc !== null) {
    doc.mustById("status").setText(`PASS: Host Isolated Exception (${gRecoveryCalls})`);
    hostFlushCmds();
  }
  return gRecoveryCalls;
}
