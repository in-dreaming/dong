// SPDX-License-Identifier: MIT
// Self-hosted Dong DevTools Overlay UI (@dong/ui + tsfg, zero-GC DirectDraw sparkline & box-model).

import {
  Document,
  Element,
  Signal,
  UiEvent,
  ddFlushScratch,
  ddWriteClear,
  ddWriteRect,
  ddWriteTextInt,
  getView,
  hostDefaultViewId,
  hostFlushCmds,
  packRgba,
  registerApp,
} from "@dong/ui";

const TAB_ELEMENTS: i32 = 0;
const TAB_PERF: i32 = 1;
const TAB_SCRIPT: i32 = 2;

const HISTORY_LEN: u32 = 120;

// Pre-allocated 120-frame ring buffers for 0-GC Sparkline DirectDraw
let gHistFrameMs: f32[] = [];
let gHistLayoutMs: f32[] = [];
let gHistPaintMs: f32[] = [];
let gHistScriptMs: f32[] = [];
let gHistDrawCalls: i32[] = [];
let gHistUberInst: i32[] = [];
let gHistHead: u32 = 0;
let gHistCount: u32 = 0;

// Cached latest metrics for zero-GC DirectDraw rendering
let gLastDrawCalls: i32 = 6;
let gLastUberInst: i32 = 128;
let gLastAtlasOccPct: i32 = 18;
let gLastGcDelta: i32 = 0;
let gLastTrapCode: i32 = 0;

// Cached box-model preview rect for zero-GC DirectDraw highlight in Elements tab
let gBoxX: f32 = 24.0;
let gBoxY: f32 = 250.0;
let gBoxW: f32 = 340.0;
let gBoxH: f32 = 112.0;
let gPadT: f32 = 8.0;
let gPadR: f32 = 8.0;
let gPadB: f32 = 8.0;
let gPadL: f32 = 8.0;
let gBdrT: f32 = 1.0;
let gBdrR: f32 = 1.0;
let gBdrB: f32 = 1.0;
let gBdrL: f32 = 1.0;
let gMarT: f32 = 6.0;
let gMarR: f32 = 6.0;
let gMarB: f32 = 6.0;
let gMarL: f32 = 6.0;
let gBoxHighlightActive: bool = true;

// DOM & reactive state
let gViewId: u32 = 1;
let gDoc: Document | null = null;
let gActiveTabSig: Signal<i32> | null = null;
let gActiveTabCached: i32 = TAB_ELEMENTS;

let gPendingStyleProp: string = "";
let gPendingStyleValue: string = "";
let gPendingStyleNodeId: string = "0";
let gInspectedNodeId: string = "1";
let gInspectedElId: string = "";
let gInspectedNodeHandle: u64 = 0;
let gTargetViewName: string = "main";

function tryApplyStyleToTargetView(prop: string, val: string): bool {
  if (prop.length === 0) {
    return false;
  }
  const targetDoc = getView(gTargetViewName);
  if (targetDoc === null) {
    return false;
  }
  let targetEl: Element | null = null;
  if (gInspectedNodeHandle !== 0) {
    targetEl = new Element(targetDoc.viewId, gInspectedNodeHandle);
  } else if (gInspectedElId.length > 0) {
    targetEl = targetDoc.getById(gInspectedElId);
  }
  if (targetEl === null) {
    return false;
  }
  targetEl.setStyle(prop, val);
  targetDoc.flush();
  return true;
}

function submitStyleOverride(prop: string, val: string): bool {
  gPendingStyleProp = prop;
  gPendingStyleValue = val;
  gPendingStyleNodeId = gInspectedNodeId;
  const applied: bool = tryApplyStyleToTargetView(prop, val);
  const doc = gDoc;
  if (doc !== null) {
    const statusEl = doc.getById("style-apply-status");
    if (statusEl !== null) {
      if (val.length === 0) {
        statusEl.setText(
          applied
            ? `Cleared live #${gInspectedNodeId}: ${prop}`
            : `Cleared #${gInspectedNodeId}: ${prop}`,
        );
      } else {
        statusEl.setText(
          applied
            ? `Applied live #${gInspectedNodeId}: ${prop}: ${val}`
            : `Queued #${gInspectedNodeId}: ${prop}: ${val}`,
        );
      }
    }
  }
  return applied;
}

function initRingBuffers(): void {
  if (toU32(gHistFrameMs.length) === HISTORY_LEN) {
    return;
  }
  gHistFrameMs = [];
  gHistLayoutMs = [];
  gHistPaintMs = [];
  gHistScriptMs = [];
  gHistDrawCalls = [];
  gHistUberInst = [];
  for (let i: u32 = 0; i < HISTORY_LEN; i = i + 1) {
    // Seed with deterministic baseline curve so initial render is immediately informative
    const wave: f32 = toF32((i * 7) % 16) * 0.15;
    gHistFrameMs.push(14.0 + wave);
    gHistLayoutMs.push(1.1 + wave * 0.15);
    gHistPaintMs.push(2.2 + wave * 0.25);
    gHistScriptMs.push(0.4 + wave * 0.1);
    gHistDrawCalls.push(6);
    gHistUberInst.push(128);
  }
  gHistHead = 0;
  gHistCount = HISTORY_LEN;
}

@no_alloc
@no_gc
function pushHistorySample(
  frameMs: f32,
  layoutMs: f32,
  paintMs: f32,
  scriptMs: f32,
  drawCalls: i32,
  uberInst: i32,
): void {
  const idx: u32 = gHistHead;
  gHistFrameMs[idx] = frameMs >= 0.0 ? frameMs : 0.0;
  gHistLayoutMs[idx] = layoutMs >= 0.0 ? layoutMs : 0.0;
  gHistPaintMs[idx] = paintMs >= 0.0 ? paintMs : 0.0;
  gHistScriptMs[idx] = scriptMs >= 0.0 ? scriptMs : 0.0;
  gHistDrawCalls[idx] = drawCalls >= 0 ? drawCalls : 0;
  gHistUberInst[idx] = uberInst >= 0 ? uberInst : 0;
  gHistHead = (idx + 1) % HISTORY_LEN;
  if (gHistCount < HISTORY_LEN) {
    gHistCount = gHistCount + 1;
  }
}

/**
 * Zero-GC DirectDraw 120-frame Perf & GPU sparkline renderer.
 * Statically verified by tsfg (@no_alloc @no_gc) to perform 0 GenGc allocations.
 */
@no_alloc
@no_gc
export function encodePerfSparklineOverlay(viewId: u32): u32 {
  return withScratch((arena: ScratchArena): u32 => {
    const scratch: ScratchSpan<u8> = arena.allocSpan<u8>(12288);
    const w: ScratchByteWriter = scratchByteWriter(scratch);

    ddWriteClear(w);

    // Chart region inside .dt-sparkline-frame (800x600 layout)
    const chartX: f32 = 28.0;
    const chartY: f32 = 248.0;
    const chartW: f32 = 720.0;
    const chartH: f32 = 176.0;
    const maxMs: f32 = 33.33;

    // Subtle chart backdrop & 16.67ms (60 FPS) / 33.33ms (30 FPS) guides
    ddWriteRect(w, chartX, chartY, chartW, chartH, 4.0, packRgba(12, 24, 42, 160));
    const y60: f32 = chartY + chartH * 0.5;
    ddWriteRect(w, chartX, y60, chartW, 1.0, 0.0, packRgba(74, 222, 128, 120));
    ddWriteRect(w, chartX, chartY + 1.0, chartW, 1.0, 0.0, packRgba(248, 113, 113, 120));

    const barW: f32 = chartW / toF32(HISTORY_LEN);
    const frameCol: u32 = packRgba(56, 189, 248, 220);
    const layoutCol: u32 = packRgba(251, 191, 36, 220);
    const paintCol: u32 = packRgba(74, 222, 128, 220);
    const scriptCol: u32 = packRgba(192, 132, 252, 235);

    const n: u32 = gHistCount;
    const startPos: u32 = n < HISTORY_LEN ? 0 : gHistHead;

    for (let i: u32 = 0; i < n; i = i + 1) {
      const idx: u32 = (startPos + i) % HISTORY_LEN;
      const x: f32 = chartX + toF32(i) * barW;
      const drawW: f32 = barW > 1.5 ? barW - 1.0 : 1.0;

      // Frame ms bar
      let fMs: f32 = gHistFrameMs[idx];
      if (fMs > maxMs) fMs = maxMs;
      const fH: f32 = (fMs / maxMs) * chartH;
      if (fH >= 1.0) {
        ddWriteRect(w, x, chartY + chartH - fH, drawW, fH, 0.0, frameCol);
      }

      // Stacked breakdown marker (layout + paint + script)
      let lMs: f32 = gHistLayoutMs[idx];
      let pMs: f32 = gHistPaintMs[idx];
      let sMs: f32 = gHistScriptMs[idx];
      if (lMs > maxMs) lMs = maxMs;
      if (pMs > maxMs) pMs = maxMs;
      if (sMs > maxMs) sMs = maxMs;

      const sH: f32 = (sMs / maxMs) * chartH;
      const pH: f32 = (pMs / maxMs) * chartH;
      const lH: f32 = (lMs / maxMs) * chartH;

      let baseY: f32 = chartY + chartH;
      if (sH >= 1.0) {
        baseY = baseY - sH;
        ddWriteRect(w, x, baseY, drawW, sH, 0.0, scriptCol);
      }
      if (pH >= 1.0) {
        baseY = baseY - pH;
        ddWriteRect(w, x, baseY, drawW, pH, 0.0, paintCol);
      }
      if (lH >= 1.0) {
        baseY = baseY - lH;
        ddWriteRect(w, x, baseY, drawW, lH, 0.0, layoutCol);
      }
    }

    // GPU & Atlas live gauge strip below chart
    const gaugeY: f32 = chartY + chartH + 8.0;
    const occW: f32 = toF32(gLastAtlasOccPct) * 2.0;
    ddWriteRect(w, chartX, gaugeY, 200.0, 8.0, 3.0, packRgba(24, 42, 68, 220));
    ddWriteRect(w, chartX, gaugeY, occW > 200.0 ? 200.0 : occW, 8.0, 3.0, packRgba(56, 189, 248, 240));
    ddWriteTextInt(w, chartX + 210.0, gaugeY - 2.0, 11.0, packRgba(125, 211, 252, 240), gLastAtlasOccPct, false);
    ddWriteTextInt(w, chartX + 260.0, gaugeY - 2.0, 11.0, packRgba(251, 191, 36, 240), gLastDrawCalls, false);
    ddWriteTextInt(w, chartX + 320.0, gaugeY - 2.0, 11.0, packRgba(74, 222, 128, 240), gLastUberInst, false);

    const written: u32 = w.offset;
    ddFlushScratch(viewId, scratch, written);
    return written;
  });
}

/**
 * Zero-GC DirectDraw Box-Model Highlight overlay for the Elements tab.
 * Draws margin (orange), padding (green), and content (cyan) quads via ScratchByteWriter.
 */
@no_alloc
@no_gc
export function encodeBoxModelOverlay(viewId: u32): u32 {
  return withScratch((arena: ScratchArena): u32 => {
    const scratch: ScratchSpan<u8> = arena.allocSpan<u8>(1024);
    const w: ScratchByteWriter = scratchByteWriter(scratch);

    ddWriteClear(w);

    if (gBoxHighlightActive) {
      // Draw normalized miniature box-model preview inside the Elements box-visual card
      const cardX: f32 = 34.0;
      const cardY: f32 = 278.0;
      const cardW: f32 = 340.0;
      const cardH: f32 = 96.0;

      // Margin ring (warm amber)
      ddWriteRect(w, cardX, cardY, cardW, cardH, 4.0, packRgba(249, 115, 22, 95));
      // Border ring (gold)
      ddWriteRect(w, cardX + 12.0, cardY + 10.0, cardW - 24.0, cardH - 20.0, 3.0, packRgba(250, 204, 21, 110));
      // Padding ring (emerald)
      ddWriteRect(w, cardX + 22.0, cardY + 18.0, cardW - 44.0, cardH - 36.0, 3.0, packRgba(74, 222, 128, 120));
      // Content box (sky blue)
      ddWriteRect(w, cardX + 36.0, cardY + 28.0, cardW - 72.0, cardH - 56.0, 2.0, packRgba(56, 189, 248, 165));

      // Numeric width x height badge in content box (0-GC)
      ddWriteTextInt(w, cardX + 122.0, cardY + 40.0, 12.0, packRgba(248, 250, 252, 255), toI32(gBoxW), false);
      ddWriteTextInt(w, cardX + 182.0, cardY + 40.0, 12.0, packRgba(248, 250, 252, 255), toI32(gBoxH), false);
    }

    const written: u32 = w.offset;
    ddFlushScratch(viewId, scratch, written);
    return written;
  });
}

@no_alloc
@no_gc
function encodeScriptStatusOverlay(viewId: u32): u32 {
  return withScratch((arena: ScratchArena): u32 => {
    const scratch: ScratchSpan<u8> = arena.allocSpan<u8>(512);
    const w: ScratchByteWriter = scratchByteWriter(scratch);
    ddWriteClear(w);

    const okCol: u32 = gLastGcDelta === 0 ? packRgba(74, 222, 128, 220) : packRgba(251, 191, 36, 220);
    const trapCol: u32 = gLastTrapCode === 0 ? packRgba(56, 189, 248, 200) : packRgba(248, 113, 113, 240);
    ddWriteRect(w, 24.0, 286.0, 356.0, 10.0, 4.0, packRgba(16, 32, 54, 220));
    ddWriteRect(w, 24.0, 286.0, gLastGcDelta === 0 ? 356.0 : 120.0, 10.0, 4.0, okCol);
    ddWriteRect(w, 396.0, 286.0, 376.0, 10.0, 4.0, trapCol);

    const written: u32 = w.offset;
    ddFlushScratch(viewId, scratch, written);
    return written;
  });
}

@no_alloc
@no_gc
function redrawActiveDirectOverlay(viewId: u32): u32 {
  if (gActiveTabCached === TAB_PERF) {
    return encodePerfSparklineOverlay(viewId);
  }
  if (gActiveTabCached === TAB_ELEMENTS) {
    return encodeBoxModelOverlay(viewId);
  }
  return encodeScriptStatusOverlay(viewId);
}

// ============================================================================
// Lightweight JSON Field Extractors (VM & AOT safe, zero external deps)
// ============================================================================
function extractJsonStringField(json: string, key: string): string {
  const needle: string = `"${key}":`;
  const startIdx: i32 = toI32(json.indexOf(needle));
  if (startIdx < 0) {
    return "";
  }
  let pos: i32 = startIdx + toI32(needle.length);
  const total: i32 = toI32(json.length);
  while (pos < total && json.charCodeAt(pos) === 32) {
    pos = pos + 1;
  }
  if (pos >= total || json.charCodeAt(pos) !== 34) {
    return "";
  }
  pos = pos + 1;
  const valStart: i32 = pos;
  while (pos < total) {
    const ch: i32 = toI32(json.charCodeAt(pos));
    if (ch === 92 && pos + 1 < total) {
      pos = pos + 2;
      continue;
    }
    if (ch === 34) {
      break;
    }
    pos = pos + 1;
  }
  return json.substring(valStart, pos);
}

function extractJsonNumberField(json: string, key: string, fallback: f64): f64 {
  const needle: string = `"${key}":`;
  const startIdx: i32 = toI32(json.indexOf(needle));
  if (startIdx < 0) {
    return fallback;
  }
  let pos: i32 = startIdx + toI32(needle.length);
  const total: i32 = toI32(json.length);
  while (pos < total && json.charCodeAt(pos) === 32) {
    pos = pos + 1;
  }
  const numStart: i32 = pos;
  let neg: bool = false;
  if (pos < total && json.charCodeAt(pos) === 45) {
    neg = true;
    pos = pos + 1;
  }
  let intPart: f64 = 0.0;
  let fracPart: f64 = 0.0;
  let fracDiv: f64 = 1.0;
  let inFrac: bool = false;
  let sawDigit: bool = false;
  while (pos < total) {
    const ch: i32 = toI32(json.charCodeAt(pos));
    if (ch >= 48 && ch <= 57) {
      sawDigit = true;
      const d: f64 = toF64(ch - 48);
      if (inFrac) {
        fracDiv = fracDiv * 10.0;
        fracPart = fracPart + d / fracDiv;
      } else {
        intPart = intPart * 10.0 + d;
      }
      pos = pos + 1;
    } else if (ch === 46 && !inFrac) {
      inFrac = true;
      pos = pos + 1;
    } else {
      break;
    }
  }
  if (!sawDigit || pos === numStart) {
    return fallback;
  }
  const val: f64 = intPart + fracPart;
  return neg ? -val : val;
}

function extractJsonObjectField(json: string, key: string): string {
  const needle: string = `"${key}":`;
  const startIdx: i32 = toI32(json.indexOf(needle));
  if (startIdx < 0) {
    return "";
  }
  let pos: i32 = startIdx + toI32(needle.length);
  const total: i32 = toI32(json.length);
  while (pos < total && json.charCodeAt(pos) === 32) {
    pos = pos + 1;
  }
  if (pos >= total || json.charCodeAt(pos) !== 123) {
    return "";
  }
  const objStart: i32 = pos;
  let depth: i32 = 0;
  let inStr: bool = false;
  while (pos < total) {
    const ch: i32 = toI32(json.charCodeAt(pos));
    if (inStr) {
      if (ch === 92 && pos + 1 < total) {
        pos = pos + 2;
        continue;
      }
      if (ch === 34) {
        inStr = false;
      }
    } else {
      if (ch === 34) {
        inStr = true;
      } else if (ch === 123) {
        depth = depth + 1;
      } else if (ch === 125) {
        depth = depth - 1;
        if (depth === 0) {
          return json.substring(objStart, pos + 1);
        }
      }
    }
    pos = pos + 1;
  }
  return "";
}

function formatTenths(v: f64): string {
  const scaled: i32 = toI32(Math.round(v * 10.0));
  const whole: i32 = scaled / 10;
  let frac: i32 = scaled % 10;
  if (frac < 0) {
    frac = -frac;
  }
  return `${whole}.${frac}`;
}

function trapCodeLabel(code: i32): string {
  if (code === 0) return "NONE";
  if (code === 1) return "OOM";
  if (code === 2) return "FUEL_EXHAUSTED";
  if (code === 3) return "STACK_OVERFLOW";
  if (code === 4) return "BOUNDS_CHECK";
  if (code === 5) return "DIV_BY_ZERO";
  if (code === 6) return "UNHANDLED_EXCEPTION";
  return `TRAP_${code}`;
}

function applyTabVisibility(doc: Document, tab: i32): void {
  const pEl = doc.getById("panel-elements");
  const pPerf = doc.getById("panel-perf");
  const pScript = doc.getById("panel-script");

  const tEl = doc.getById("tab-elements");
  const tPerf = doc.getById("tab-perf");
  const tScript = doc.getById("tab-script");

  if (pEl !== null) {
    if (tab === TAB_ELEMENTS) pEl.removeClass("hidden");
    else pEl.addClass("hidden");
  }
  if (pPerf !== null) {
    if (tab === TAB_PERF) pPerf.removeClass("hidden");
    else pPerf.addClass("hidden");
  }
  if (pScript !== null) {
    if (tab === TAB_SCRIPT) pScript.removeClass("hidden");
    else pScript.addClass("hidden");
  }

  if (tEl !== null) {
    if (tab === TAB_ELEMENTS) tEl.addClass("active");
    else tEl.removeClass("active");
  }
  if (tPerf !== null) {
    if (tab === TAB_PERF) tPerf.addClass("active");
    else tPerf.removeClass("active");
  }
  if (tScript !== null) {
    if (tab === TAB_SCRIPT) tScript.addClass("active");
    else tScript.removeClass("active");
  }
}

export function main(): i32 {
  initRingBuffers();

  registerApp((doc: Document): void => {
    gDoc = doc;
    gViewId = doc.viewId;

    const activeTab = new Signal<i32>(TAB_ELEMENTS);
    gActiveTabSig = activeTab;

    activeTab.subscribe((tab: i32): void => {
      gActiveTabCached = tab;
      applyTabVisibility(doc, tab);
      redrawActiveDirectOverlay(gViewId);
    });

    const tabElBtn = doc.getById("tab-elements");
    if (tabElBtn !== null) {
      tabElBtn.on("click", (_ev: UiEvent): void => {
        activeTab.set(TAB_ELEMENTS);
      });
    }

    const tabPerfBtn = doc.getById("tab-perf");
    if (tabPerfBtn !== null) {
      tabPerfBtn.on("click", (_ev: UiEvent): void => {
        activeTab.set(TAB_PERF);
      });
    }

    const tabScriptBtn = doc.getById("tab-script");
    if (tabScriptBtn !== null) {
      tabScriptBtn.on("click", (_ev: UiEvent): void => {
        activeTab.set(TAB_SCRIPT);
      });
    }

    const propInput = doc.getById("style-prop-input");
    const valInput = doc.getById("style-val-input");

    const applyBtn = doc.getById("btn-apply-style");
    if (applyBtn !== null) {
      applyBtn.on("click", (_ev: UiEvent): void => {
        const prop: string = propInput !== null ? propInput.getValue().trim() : "";
        const val: string = valInput !== null ? valInput.getValue().trim() : "";
        submitStyleOverride(prop, val);
      });
    }

    const clearBtn = doc.getById("btn-clear-style");
    if (clearBtn !== null) {
      clearBtn.on("click", (_ev: UiEvent): void => {
        const prop: string = propInput !== null ? propInput.getValue().trim() : "";
        submitStyleOverride(prop, "");
      });
    }
  });

  return 0;
}

// ============================================================================
// Exported Host Bridge Functions (called by dong_appcore & tests)
// ============================================================================

export function setActiveTab(tab: i32): void {
  const clamped: i32 = tab < 0 ? 0 : (tab > 2 ? 2 : tab);
  gActiveTabCached = clamped;
  const sig = gActiveTabSig;
  if (sig !== null) {
    sig.forceSet(clamped);
  } else {
    const vid: u32 = gViewId > 0 ? gViewId : hostDefaultViewId();
    redrawActiveDirectOverlay(vid);
  }
  hostFlushCmds();
}

export function getActiveTab(): i32 {
  return gActiveTabCached;
}

export function updateDevtoolsStats(
  frameMs: f64,
  layoutMs: f64,
  paintMs: f64,
  scriptMs: f64,
  domNodes: i32,
  layoutDirty: i32,
  drawCalls: i32,
  uberInstances: i32,
  atlasPages: i32,
  atlasOccupancy: f64,
  gcAllocTotal: i64,
  gcAllocDelta: i32,
  fuelUsed: i64,
  lastTrapCode: i32,
): void {
  initRingBuffers();
  pushHistorySample(
    toF32(frameMs),
    toF32(layoutMs),
    toF32(paintMs),
    toF32(scriptMs),
    drawCalls,
    uberInstances,
  );

  gLastDrawCalls = drawCalls;
  gLastUberInst = uberInstances;
  const occPct: i32 = toI32(Math.round(atlasOccupancy * 100.0));
  gLastAtlasOccPct = occPct < 0 ? 0 : (occPct > 100 ? 100 : occPct);
  gLastGcDelta = gcAllocDelta;
  gLastTrapCode = lastTrapCode;

  const doc = gDoc;
  if (doc !== null) {
    const fps: i32 = frameMs > 0.1 ? toI32(Math.round(1000.0 / frameMs)) : 0;
    const headerFps = doc.getById("dt-header-fps");
    if (headerFps !== null) {
      headerFps.setText(`${formatTenths(frameMs)} ms | ${fps} FPS`);
    }

    const elFrame = doc.getById("perf-frame-ms");
    if (elFrame !== null) elFrame.setText(`${formatTenths(frameMs)} ms`);

    const elLayout = doc.getById("perf-layout-ms");
    if (elLayout !== null) elLayout.setText(`${formatTenths(layoutMs)} ms`);

    const elPaint = doc.getById("perf-paint-ms");
    if (elPaint !== null) elPaint.setText(`${formatTenths(paintMs)} ms`);

    const elScript = doc.getById("perf-script-ms");
    if (elScript !== null) elScript.setText(`${formatTenths(scriptMs)} ms`);

    const elDom = doc.getById("perf-dom-nodes");
    if (elDom !== null) elDom.setText(`${domNodes} / ${layoutDirty}`);

    const elDraws = doc.getById("perf-draw-calls");
    if (elDraws !== null) elDraws.setText(`${drawCalls}`);

    const elUber = doc.getById("perf-uber-inst");
    if (elUber !== null) elUber.setText(`${uberInstances}`);

    const elAtlas = doc.getById("perf-atlas");
    if (elAtlas !== null) elAtlas.setText(`${atlasPages}p ${gLastAtlasOccPct}%`);

    const elGcTot = doc.getById("script-gc-total");
    if (elGcTot !== null) elGcTot.setText(`${gcAllocTotal}`);

    const elGcDelta = doc.getById("script-gc-delta");
    if (elGcDelta !== null) {
      elGcDelta.setText(gcAllocDelta === 0 ? "0 (0-GC)" : `+${gcAllocDelta}`);
    }

    const elFuel = doc.getById("script-fuel-used");
    if (elFuel !== null) elFuel.setText(`${fuelUsed}`);

    const elTrapCode = doc.getById("script-trap-code");
    if (elTrapCode !== null) elTrapCode.setText(`${lastTrapCode}`);

    const elTrapName = doc.getById("script-trap-name");
    if (elTrapName !== null) elTrapName.setText(trapCodeLabel(lastTrapCode));

    const elStatus = doc.getById("script-status");
    if (elStatus !== null) {
      if (lastTrapCode === 0) {
        elStatus.setText("Healthy — 0 traps recorded");
      } else {
        elStatus.setText(`Trap ${lastTrapCode}: ${trapCodeLabel(lastTrapCode)}`);
      }
    }
  }

  const vid: u32 = gViewId > 0 ? gViewId : hostDefaultViewId();
  redrawActiveDirectOverlay(vid);
  hostFlushCmds();
}

export function updateInspectedNode(json: string): void {
  const tag: string = extractJsonStringField(json, "tag");
  const elId: string = extractJsonStringField(json, "id");
  const cls: string = extractJsonStringField(json, "className");
  const textPrev: string = extractJsonStringField(json, "textPreview");
  const nodeIdNum: i32 = toI32(extractJsonNumberField(json, "nodeId", 0.0));
  const nodeGenNum: i32 = toI32(extractJsonNumberField(json, "nodeGen", 0.0));
  const childCount: i32 = toI32(extractJsonNumberField(json, "childCount", 0.0));

  const boxJson: string = extractJsonObjectField(json, "box");
  const bx: f64 = extractJsonNumberField(boxJson.length > 0 ? boxJson : json, "x", 0.0);
  const by: f64 = extractJsonNumberField(boxJson.length > 0 ? boxJson : json, "y", 0.0);
  const bw: f64 = extractJsonNumberField(boxJson.length > 0 ? boxJson : json, "width", 0.0);
  const bh: f64 = extractJsonNumberField(boxJson.length > 0 ? boxJson : json, "height", 0.0);

  const padJson: string = extractJsonObjectField(boxJson.length > 0 ? boxJson : json, "padding");
  if (padJson.length > 0) {
    gPadT = toF32(extractJsonNumberField(padJson, "top", 0.0));
    gPadR = toF32(extractJsonNumberField(padJson, "right", 0.0));
    gPadB = toF32(extractJsonNumberField(padJson, "bottom", 0.0));
    gPadL = toF32(extractJsonNumberField(padJson, "left", 0.0));
  }
  const bdrJson: string = extractJsonObjectField(boxJson.length > 0 ? boxJson : json, "border");
  if (bdrJson.length > 0) {
    gBdrT = toF32(extractJsonNumberField(bdrJson, "top", 0.0));
    gBdrR = toF32(extractJsonNumberField(bdrJson, "right", 0.0));
    gBdrB = toF32(extractJsonNumberField(bdrJson, "bottom", 0.0));
    gBdrL = toF32(extractJsonNumberField(bdrJson, "left", 0.0));
  }
  const marJson: string = extractJsonObjectField(boxJson.length > 0 ? boxJson : json, "margin");
  if (marJson.length > 0) {
    gMarT = toF32(extractJsonNumberField(marJson, "top", 0.0));
    gMarR = toF32(extractJsonNumberField(marJson, "right", 0.0));
    gMarB = toF32(extractJsonNumberField(marJson, "bottom", 0.0));
    gMarL = toF32(extractJsonNumberField(marJson, "left", 0.0));
  }

  gInspectedNodeId = `${nodeIdNum}`;
  gInspectedElId = elId;
  if (nodeIdNum > 0 && nodeGenNum > 0) {
    gInspectedNodeHandle = (toU64(nodeGenNum) << 32) | toU64(nodeIdNum);
  } else {
    gInspectedNodeHandle = 0;
  }
  gBoxX = toF32(bx);
  gBoxY = toF32(by);
  gBoxW = toF32(bw);
  gBoxH = toF32(bh);
  gBoxHighlightActive = true;

  const doc = gDoc;
  if (doc !== null) {
    const tagDisplay: string = tag.length > 0 ? `<${tag}> #${nodeIdNum}` : `#${nodeIdNum}`;
    const nodeTagEl = doc.getById("el-node-tag");
    if (nodeTagEl !== null) nodeTagEl.setText(tagDisplay);

    const nodeIdEl = doc.getById("el-node-id");
    if (nodeIdEl !== null) nodeIdEl.setText(elId.length > 0 ? `#${elId}` : "(none)");

    const nodeClsEl = doc.getById("el-node-class");
    if (nodeClsEl !== null) nodeClsEl.setText(cls.length > 0 ? cls : "(none)");

    const nodeTxtEl = doc.getById("el-node-text");
    if (nodeTxtEl !== null) nodeTxtEl.setText(textPrev.length > 0 ? textPrev : "(empty)");

    const nodeChildEl = doc.getById("el-node-children");
    if (nodeChildEl !== null) nodeChildEl.setText(`${childCount}`);

    const boxRectEl = doc.getById("el-box-rect");
    if (boxRectEl !== null) {
      boxRectEl.setText(`${toI32(bw)} x ${toI32(bh)} @ (${toI32(bx)}, ${toI32(by)})`);
    }

    const boxEdgesEl = doc.getById("el-box-edges");
    if (boxEdgesEl !== null) {
      boxEdgesEl.setText(
        `pad: ${toI32(gPadT)}/${toI32(gPadR)}/${toI32(gPadB)}/${toI32(gPadL)} | bdr: ${toI32(gBdrT)}/${toI32(gBdrR)}/${toI32(gBdrB)}/${toI32(gBdrL)} | margin: ${toI32(gMarT)}/${toI32(gMarR)}/${toI32(gMarB)}/${toI32(gMarL)}`,
      );
    }

    const styleEl = doc.getById("el-computed-summary");
    if (styleEl !== null) {
      const disp: string = extractJsonStringField(json, "display");
      const pos: string = extractJsonStringField(json, "position");
      const col: string = extractJsonStringField(json, "color");
      const bg: string = extractJsonStringField(json, "background-color");
      styleEl.setText(
        `display: ${disp.length > 0 ? disp : "block"}; position: ${pos.length > 0 ? pos : "static"}; color: ${col.length > 0 ? col : "inherit"}; bg: ${bg.length > 0 ? bg : "transparent"}`,
      );
    }
  }

  if (gActiveTabCached === TAB_ELEMENTS) {
    const vid: u32 = gViewId > 0 ? gViewId : hostDefaultViewId();
    encodeBoxModelOverlay(vid);
  }
  hostFlushCmds();
}

export function setBoxModelEdges(
  padT: f64,
  padR: f64,
  padB: f64,
  padL: f64,
  marT: f64,
  marR: f64,
  marB: f64,
  marL: f64,
): void {
  gPadT = toF32(padT);
  gPadR = toF32(padR);
  gPadB = toF32(padB);
  gPadL = toF32(padL);
  gMarT = toF32(marT);
  gMarR = toF32(marR);
  gMarB = toF32(marB);
  gMarL = toF32(marL);
  if (gActiveTabCached === TAB_ELEMENTS) {
    const vid: u32 = gViewId > 0 ? gViewId : hostDefaultViewId();
    encodeBoxModelOverlay(vid);
  }
}

/**
 * Pure zero-GC benchmark & verification hook:
 * Runs N consecutive 120-frame sparkline DirectDraw frames with 0 GenGc allocations.
 */
@no_alloc
@no_gc
export function runZeroGcSparklineFrames(frameCount: i32): i32 {
  const n: u32 = frameCount > 0 ? toU32(frameCount) : 1;
  const vid: u32 = gViewId > 0 ? gViewId : hostDefaultViewId();
  let totalBytes: u32 = 0;
  for (let i: u32 = 0; i < n; i = i + 1) {
    const fMs: f32 = 14.0 + toF32(i % 12) * 0.5;
    pushHistorySample(fMs, 1.2, 2.1, 0.4, gLastDrawCalls, gLastUberInst);
    totalBytes = totalBytes + encodePerfSparklineOverlay(vid);
  }
  return toI32(totalBytes);
}

export function getSparklineSampleCount(): i32 {
  return toI32(gHistCount);
}

export function getPendingStyleOverrideProp(): string {
  return gPendingStyleProp;
}

export function getPendingStyleOverrideValue(): string {
  return gPendingStyleValue;
}

export function getPendingStyleOverrideNodeId(): string {
  return gPendingStyleNodeId;
}

export function __devtools_pending_style_node_id(): string {
  return gPendingStyleNodeId;
}

export function setTargetViewName(viewName: string): void {
  gTargetViewName = viewName.length > 0 ? viewName : "main";
}

export function applyStyleOverrideToTarget(prop: string, value: string): bool {
  return submitStyleOverride(prop.trim(), value.trim());
}

export function clearPendingStyleOverride(): void {
  gPendingStyleProp = "";
  gPendingStyleValue = "";
  gPendingStyleNodeId = "0";
}
