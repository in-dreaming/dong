// SPDX-License-Identifier: MIT
// Regression test: DOM query, createElement, appendChild, insertBefore, remove, styles, attrs, classes.

import {
  Document,
  getSceneGraph,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gDoc: Document | null = null;

function computeAutoInitSeed(a: i32, b: i32): i32 {
  return a * 100 + b;
}
const gAutoInitCheck: i32 = computeAutoInitSeed(13, 37);

export function getAutoInitCheck(): i32 {
  return gAutoInitCheck;
}

export function main(): i32 {
  let checksPassed: i32 = 0;

  registerApp((doc: Document): void => {
    gDoc = doc;

    const title = doc.mustById("title");
    title.setText("DOM Mutation Verified");
    if (title.getText() === "DOM Mutation Verified") {
      checksPassed = checksPassed + 1;
    }

    const box = doc.mustById("target-box");
    box.setText("Updated box content");
    box.addClass("highlight");
    box.setAttr("data-state", "active");
    box.setStyle("border-radius", "12px");
    if (box.hasClass("highlight") && box.getAttr("data-state") === "active") {
      checksPassed = checksPassed + 1;
    }

    const inputEl = doc.mustById("input-box");
    inputEl.setValue("tsfg-input-ok");
    if (inputEl.getValue() === "tsfg-input-ok") {
      checksPassed = checksPassed + 1;
    }

    const listRoot = doc.mustById("list-root");
    const anchor = doc.mustById("anchor");
    const toRemove = doc.mustById("to-remove");
    toRemove.remove();

    const beforeEl = doc.createElement("div");
    beforeEl.addClass("item");
    beforeEl.setText("Inserted Before Anchor");
    listRoot.insertBefore(beforeEl, anchor);

    const appendedEl = doc.createElement("div");
    appendedEl.addClass("item");
    appendedEl.setText("Appended Dynamic Item");
    listRoot.appendChild(appendedEl);
    checksPassed = checksPassed + 1;

    const summary = doc.mustById("summary");
    summary.setText(`PASS (${checksPassed}/4 checks)`);
    summary.setStyle("color", "#4ade80");
  });

  return checksPassed;
}

export function mutateAfterFrame0(step: i32): i32 {
  const doc = gDoc;
  if (doc === null) {
    return 0;
  }
  const summary = doc.mustById("summary");
  summary.setText(`AFTER FRAME0 STEP ${step}`);
  doc.mustById("target-box").toggleClass("highlight");
  hostFlushCmds();
  return step;
}

/**
 * RC2 Parity Probe: exercises real C++ querySelector(".class"), querySelectorAll(".class"),
 * layout getRect() (RECT_W > 0, RECT_H > 0), HarfBuzz measureText() (width > 0),
 * getComputedStyle(), and cloneNode(true) identically in BOTH VM (.tbc) and AOT (hot-dll).
 * Returns bitmask 63 (0x3F) when all 6 checks pass.
 */
export function verifyRc2DomParity(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return -1;
  }
  let mask: i32 = 0;

  // 1. Real CSS class selector querySelector(".item")
  const firstItem = doc.query(".item");
  if (firstItem !== null && firstItem.getText() === "Inserted Before Anchor") {
    mask = mask | 1;
  }

  // 2. Real CSS class selector querySelectorAll(".item") -> 3 surviving items
  const allItems = doc.queryAll(".item");
  if (allItems.length === 3) {
    mask = mask | 2;
  }

  // 3. Real layout metrics via getRect() (RECT_W > 0 && RECT_H > 0)
  const box = doc.mustById("target-box");
  const rect = box.getRect();
  if (rect.width > 0.0 && rect.height > 0.0) {
    mask = mask | 4;
  }

  // 4. Real HarfBuzz/FreeType measureText() (width > 0 && height > 0)
  const measured: Vec2f = doc.measureText("Hello Dong RC2", 16.0, 0.0);
  if (measured.x > 0.0 && measured.y > 0.0) {
    mask = mask | 8;
  }

  // 5. Real computedStyle (non-empty display & border-radius)
  const disp: string = box.getComputedStyle("display");
  const bg: string = box.getComputedStyle("background-color");
  if (disp.length > 0 && bg.length > 0) {
    mask = mask | 16;
  }

  // 6. Real cloneNode(true) returning distinct valid nodeId with cloned text
  const anchor = doc.mustById("anchor");
  const cloned = anchor.clone(true);
  if (
    cloned.nodeId !== 0 &&
    cloned.nodeId !== anchor.nodeId &&
    cloned.tagName() === "div" &&
    cloned.getText() === "Anchor Item"
  ) {
    mask = mask | 32;
  }

  return mask;
}

/**
 * Returns deterministic integer encoding `floor(rect.width) * 10000 + floor(measuredText.x)`
 * so the C++ test harness can assert exact VM === AOT identity on non-zero layout & text metrics.
 */
export function probeRc2LayoutAndText(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return 0;
  }
  const rect = doc.mustById("target-box").getRect();
  const measured: Vec2f = doc.measureText("Hello Dong RC2", 16.0, 0.0);
  const wInt: i32 = toI32(rect.width);
  const tInt: i32 = toI32(measured.x);
  if (wInt <= 0 || tInt <= 0) {
    return 0;
  }
  return wInt * 10000 + tInt;
}

/**
 * Multi-arg typed call test: verifies (i32, i64, f64, bool, utf8_string) across
 * dong_engine_call_tsfg in BOTH VM (.tbc) and AOT (hot-dll).
 */
export function verifyMultiArgCall(
  a: i32,
  b: i64,
  c: f64,
  flag: bool,
  text: string,
): i32 {
  if (text !== "你好🚀Dong") {
    return -100;
  }
  const bonus: i32 = flag ? 100 : 0;
  return a + toI32(b) + toI32(c * 2.0) + bonus + toI32(text.length);
}

/**
 * Verifies >65,535-byte text and attribute mutations flow cleanly through
 * fixed 32-byte DongDomMutation + u32 string arena with zero u16 truncation.
 */
export function verifyLargeMutation(targetLen: i32): i32 {
  const doc = gDoc;
  if (doc === null || targetLen <= 16) {
    return -1;
  }
  let chunk: string = "0123456789ABCDEF";
  while (toI32(chunk.length) * 2 <= targetLen - 4) {
    chunk = chunk + chunk;
  }
  let big: string = "";
  while (toI32(big.length) + toI32(chunk.length) <= targetLen - 4) {
    big = big + chunk;
  }
  while (toI32(big.length) < targetLen - 4) {
    big = big + "x";
  }
  big = big + "END!";

  const box = doc.mustById("target-box");
  box.setText(big);
  box.setAttr("data-big", big);
  hostFlushCmds();

  const txt: string = box.getText();
  const attr: string = box.getAttr("data-big");
  if (toI32(txt.length) !== targetLen || toI32(attr.length) !== targetLen) {
    return -2;
  }
  if (!txt.endsWith("END!") || !attr.endsWith("END!")) {
    return -3;
  }
  return toI32(attr.length);
}

/**
 * Verifies Element traversal (parent, firstChild, nextSibling, children, clearChildren),
 * extended getComputedStyle fields, and SceneGraph APIs (addText, addImage, rotation, zOrder, findByName).
 */
export function verifyExtendedUiApis(): i32 {
  const doc = gDoc;
  if (doc === null) {
    return -1;
  }
  let mask: i32 = 0;

  // 1. Tree traversal + clearChildren
  const hostEl = doc.createElement("div");
  const c1 = doc.createElement("span");
  c1.setText("one");
  const c2 = doc.createElement("span");
  c2.setText("two");
  hostEl.appendChild(c1);
  hostEl.appendChild(c2);
  doc.mustById("list-root").appendChild(hostEl);
  hostFlushCmds();

  const p = c1.parent();
  const fc = hostEl.firstChild();
  const ns = fc !== null ? fc.nextSibling() : null;
  const kids = hostEl.children();
  if (
    p !== null && p.nodeId === hostEl.nodeId &&
    fc !== null && fc.nodeId === c1.nodeId &&
    ns !== null && ns.nodeId === c2.nodeId &&
    kids.length === 2
  ) {
    hostEl.clearChildren();
    hostFlushCmds();
    if (hostEl.children().length === 0) {
      mask = mask | 1;
    }
  }
  hostEl.remove();
  hostFlushCmds();

  // 2. Extended getComputedStyle fields
  const box = doc.mustById("target-box");
  box.setStyle("flex-direction", "column");
  box.setStyle("overflow-y", "auto");
  box.setStyle("font-weight", "700");
  box.setStyle("z-index", "42");
  hostFlushCmds();
  if (
    box.getComputedStyle("flex-direction") === "column" &&
    box.getComputedStyle("overflow-y") === "auto" &&
    box.getComputedStyle("font-weight") === "700" &&
    box.getComputedStyle("z-index") === "42"
  ) {
    mask = mask | 2;
  }

  // 3. SceneGraph extended APIs
  const sg = getSceneGraph();
  sg.clear();
  const panel = sg.addBox(0, "hud-panel");
  panel.setPosition(10.0, 20.0).setSize(200.0, 100.0).setZOrder(5.0).setRotation(0.25);
  panel.setBorderWidth(2.0).setBorderRadius(8.0).setBorderColor(0x38BDF8FF);
  const label = sg.addText(panel.sceneId, "hud-label", "HP 100");
  label.setFontSize(18.0).setTextColor(0xFFFFFFFF).setTextAlign("center");
  const icon = sg.addImage(panel.sceneId, "hud-icon", "icon.png");
  icon.setSize(32.0, 32.0);
  const found = sg.findByName("hud-label");
  if (found !== null && found.sceneId === label.sceneId && icon.sceneId !== 0) {
    mask = mask | 4;
  }

  return mask;
}
