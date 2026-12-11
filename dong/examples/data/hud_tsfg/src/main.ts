// SPDX-License-Identifier: MIT
// 3D Floor Gallery HUD overlay controller (called via dong_overlay_call_tsfg).

import {
  Document,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gDoc: Document | null = null;
let gShowHelp: bool = false;

export function main(): i32 {
  registerApp((doc: Document): void => {
    gDoc = doc;
  });
  return 0;
}

export function updateFPS(fps: i32): i32 {
  const doc = gDoc;
  if (doc === null) {
    return 0;
  }
  const elem = doc.getById("fps-value");
  if (elem !== null) {
    elem.setText(`${fps}`);
    hostFlushCmds();
  }
  return fps;
}

export function setHelpVisible(visible: i32): i32 {
  gShowHelp = visible !== 0;
  const doc = gDoc;
  if (doc === null) {
    return 0;
  }
  const panel = doc.getById("help-panel");
  const hint = doc.getById("help-hint");
  if (gShowHelp) {
    if (panel !== null) panel.addClass("visible");
    if (hint !== null) hint.setStyle("display", "none");
  } else {
    if (panel !== null) panel.removeClass("visible");
    if (hint !== null) hint.setStyle("display", "block");
  }
  hostFlushCmds();
  return gShowHelp ? 1 : 0;
}

export function toggleHelp(): i32 {
  return setHelpVisible(gShowHelp ? 0 : 1);
}
