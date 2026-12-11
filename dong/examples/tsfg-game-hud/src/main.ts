// SPDX-License-Identifier: MIT
// Flagship Example 3: Game HUD with DOM Controls + @no_alloc @no_gc Zero-GC Direct Draw Loop.

import {
  Document,
  Signal,
  UiEvent,
  ddFlushScratch,
  ddWriteCircleVec,
  ddWriteClear,
  ddWriteRect,
  ddWriteRectVec,
  ddWriteTextInt,
  hostDefaultViewId,
  hostFlushCmds,
  packRgba,
  registerApp,
  setFrameHandler,
} from "@dong/ui";

// Fixed-capacity SoA arrays pre-allocated once in main() for zero-GC hot loop
const BLIP_COUNT: u32 = 8;
const DMG_COUNT: u32 = 4;

let gBlipAngle: f32[] = [];
let gBlipSpeed: f32[] = [];
let gBlipRadius: f32[] = [];
let gBlipHostile: u8[] = [];

let gDmgBaseX: f32[] = [];
let gDmgBaseY: f32[] = [];
let gDmgAmount: i32[] = [];

let gHudViewId: u32 = 1;
let gFrameTick: u32 = 0;
let gHpCached: i32 = 85;
let gMpCached: i32 = 60;
let gScoreCached: i32 = 12750;

let gHpSig: Signal<i32> | null = null;
let gMpSig: Signal<i32> | null = null;
let gScoreSig: Signal<i32> | null = null;

function initPreallocatedState(): void {
  gBlipAngle = [0.2, 1.1, 2.0, 2.9, 3.7, 4.5, 5.2, 5.9];
  gBlipSpeed = [0.025, -0.018, 0.032, 0.015, -0.028, 0.021, -0.014, 0.036];
  gBlipRadius = [18.0, 30.0, 44.0, 24.0, 50.0, 36.0, 48.0, 22.0];
  gBlipHostile = [1, 1, 0, 1, 0, 1, 1, 0];

  gDmgBaseX = [340.0, 415.0, 470.0, 380.0];
  gDmgBaseY = [260.0, 225.0, 275.0, 310.0];
  gDmgAmount = [-24, 15, -42, -18];
}

/**
 * Pure zero-copy, zero-GC Direct Draw HUD frame encoder.
 * Statically verified by tsfg (@no_alloc @no_gc) to perform 0 GenGc allocations,
 * flushing the ValueArena ScratchSpan<u8> directly to C++ with zero copy.
 */
@no_alloc
@no_gc
export function encodeHudOverlayFrame(
  viewId: u32,
  frameIdx: u32,
  hpVal: i32,
  mpVal: i32,
): u32 {
  return withScratch((arena: ScratchArena): u32 => {
    const scratch: ScratchSpan<u8> = arena.allocSpan<u8>(1536);
    const w: ScratchByteWriter = scratchByteWriter(scratch);

    ddWriteClear(w);

    // 1. Tactical center reticle using Vec2f math
    const center: Vec2f = vec2f(400.0, 300.0);
    const reticleCol: u32 = packRgba(90, 215, 255, 220);
    const coreCol: u32 = packRgba(255, 230, 80, 255);
    ddWriteRectVec(w, vecAdd(center, vec2f(-18.0, -1.5)), vec2f(10.0, 3.0), 1.0, reticleCol);
    ddWriteRectVec(w, vecAdd(center, vec2f(8.0, -1.5)), vec2f(10.0, 3.0), 1.0, reticleCol);
    ddWriteRectVec(w, vecAdd(center, vec2f(-1.5, -18.0)), vec2f(3.0, 10.0), 1.0, reticleCol);
    ddWriteRectVec(w, vecAdd(center, vec2f(-1.5, 8.0)), vec2f(3.0, 10.0), 1.0, reticleCol);
    ddWriteCircleVec(w, center, 3.0, coreCol);

    // 2. Radar minimap blips (bottom-right box centered at (718, 518) for 800x600)
    const radarCenter: Vec2f = vec2f(718.0, 518.0);
    ddWriteCircleVec(w, radarCenter, 4.0, packRgba(52, 152, 219, 255));
    const tF: f32 = toF32(frameIdx);
    const hostileCol: u32 = packRgba(231, 76, 60, 240);
    const allyCol: u32 = packRgba(46, 204, 113, 240);
    for (let i: u32 = 0; i < BLIP_COUNT; i = i + 1) {
      const ang: f32 = gBlipAngle[i] + gBlipSpeed[i] * tF;
      const dist: f32 = gBlipRadius[i];
      const offset: Vec2f = vecScale(
        vec2f(toF32(Math.cos(toF64(ang))), toF32(Math.sin(toF64(ang)))),
        dist,
      );
      const blipPos: Vec2f = vecAdd(radarCenter, offset);
      const col: u32 = gBlipHostile[i] !== 0 ? hostileCol : allyCol;
      ddWriteCircleVec(w, blipPos, 3.5, col);
    }

    // 3. Floating combat damage / heal popups (zero-GC integer formatting)
    const dmgBgCol: u32 = packRgba(12, 24, 42, 190);
    const dmgTextCol: u32 = packRgba(255, 107, 107, 255);
    const healTextCol: u32 = packRgba(74, 222, 128, 255);
    for (let j: u32 = 0; j < DMG_COUNT; j = j + 1) {
      const phase: u32 = (frameIdx + j * 17) % 60;
      const lift: f32 = toF32(phase) * 0.75;
      const pos: Vec2f = vecAdd(vec2f(gDmgBaseX[j], gDmgBaseY[j]), vec2f(0.0, -lift));
      const amt: i32 = gDmgAmount[j];
      ddWriteRectVec(w, vecAdd(pos, vec2f(-6.0, -4.0)), vec2f(48.0, 22.0), 4.0, dmgBgCol);
      ddWriteTextInt(
        w,
        pos.x,
        pos.y,
        15.0,
        amt >= 0 ? healTextCol : dmgTextCol,
        amt,
        amt >= 0,
      );
    }

    // 4. Compact direct-draw status pill (HP/MP mini indicators + frame tick)
    const barBg: u32 = packRgba(20, 36, 58, 220);
    const hpColor: u32 = hpVal > 60
      ? packRgba(39, 174, 96, 255)
      : (hpVal > 30 ? packRgba(243, 156, 18, 255) : packRgba(231, 76, 60, 255));
    const mpColor: u32 = packRgba(52, 152, 219, 255);
    const hpW: f32 = toF32(hpVal) * 1.4;
    const mpW: f32 = toF32(mpVal) * 1.4;
    ddWriteRect(w, 330.0, 56.0, 140.0, 6.0, 3.0, barBg);
    ddWriteRect(w, 330.0, 56.0, hpW, 6.0, 3.0, hpColor);
    ddWriteRect(w, 330.0, 66.0, 140.0, 5.0, 2.0, barBg);
    ddWriteRect(w, 330.0, 66.0, mpW, 5.0, 2.0, mpColor);
    ddWriteTextInt(w, 330.0, 76.0, 12.0, packRgba(124, 212, 253, 230), toI32(frameIdx), false);

    const written: u32 = w.offset;
    ddFlushScratch(viewId, scratch, written);
    return written;
  });
}

function onHudFrame(viewId: u32, _dtMs: f32): void {
  gFrameTick = gFrameTick + 1;
  encodeHudOverlayFrame(viewId, gFrameTick, gHpCached, gMpCached);
}

export function main(): i32 {
  initPreallocatedState();

  registerApp((doc: Document): void => {
    gHudViewId = doc.viewId;

    const hp = new Signal<i32>(85);
    const mp = new Signal<i32>(60);
    const score = new Signal<i32>(12750);
    gHpSig = hp;
    gMpSig = mp;
    gScoreSig = score;

    const hpText = doc.mustById("hp-text");
    const hpFill = doc.mustById("hp-fill");
    const mpText = doc.mustById("mp-text");
    const mpFill = doc.mustById("mp-fill");
    const scoreVal = doc.mustById("score-value");
    const telemetry = doc.mustById("hud-telemetry");

    hp.subscribe((val: i32): void => {
      gHpCached = val;
      hpText.setText(`${val}/100`);
      hpFill.setStyle("width", `${val}%`);
      const color: string = val > 60 ? "#27ae60" : (val > 30 ? "#f39c12" : "#e74c3c");
      hpFill.setStyle("background-color", color);
    });

    mp.subscribe((val: i32): void => {
      gMpCached = val;
      mpText.setText(`${val}/100`);
      mpFill.setStyle("width", `${val}%`);
    });

    score.subscribe((val: i32): void => {
      gScoreCached = val;
      scoreVal.setText(`${val}`);
    });

    doc.mustById("btn-damage").on("click", (_ev: UiEvent): void => {
      const next: i32 = hp.get() - 15;
      hp.set(next < 0 ? 0 : next);
      score.set(score.get() + 250);
      telemetry.setText("DirectDraw: Damage hit");
      encodeHudOverlayFrame(gHudViewId, gFrameTick + 1, gHpCached, gMpCached);
    });

    doc.mustById("btn-heal").on("click", (_ev: UiEvent): void => {
      const next: i32 = hp.get() + 20;
      hp.set(next > 100 ? 100 : next);
      telemetry.setText("DirectDraw: Healed");
      encodeHudOverlayFrame(gHudViewId, gFrameTick + 1, gHpCached, gMpCached);
    });

    doc.mustById("btn-cast").on("click", (_ev: UiEvent): void => {
      const nextMp: i32 = mp.get() - 15;
      mp.set(nextMp < 0 ? 100 : nextMp);
      score.set(score.get() + 500);
      telemetry.setText("DirectDraw: Spell cast");
      encodeHudOverlayFrame(gHudViewId, gFrameTick + 1, gHpCached, gMpCached);
    });

    // Register zero-GC per-frame Direct Draw callback and render frame 0 overlay immediately
    setFrameHandler(onHudFrame);
    telemetry.setText("DirectDraw: Zero-GC Ready");
    encodeHudOverlayFrame(gHudViewId, 0, gHpCached, gMpCached);
  });

  return 0;
}

/**
 * Runs N consecutive zero-GC Direct Draw frames (used by 1,000-frame zero-GC verification).
 * Returns total encoded command bytes across all frames.
 */
export function runZeroGcHudFrames(frameCount: i32): i32 {
  const n: u32 = frameCount > 0 ? toU32(frameCount) : 1;
  let totalBytes: u32 = 0;
  const vid: u32 = gHudViewId > 0 ? gHudViewId : hostDefaultViewId();
  for (let i: u32 = 0; i < n; i = i + 1) {
    gFrameTick = gFrameTick + 1;
    const written: u32 = encodeHudOverlayFrame(vid, gFrameTick, gHpCached, gMpCached);
    totalBytes = totalBytes + written;
  }
  return toI32(totalBytes);
}

/** Deterministic combat state trigger for --call-after-frame0 multi-frame testing. */
export function applyCombatAction(action: i32): i32 {
  const hp = gHpSig;
  const mp = gMpSig;
  const score = gScoreSig;
  if (hp === null || mp === null || score === null) {
    return 0;
  }
  if (action === 0) {
    const next: i32 = hp.get() - 25;
    hp.set(next < 0 ? 0 : next);
    score.set(score.get() + 250);
  } else if (action === 1) {
    const next: i32 = hp.get() + 20;
    hp.set(next > 100 ? 100 : next);
  } else {
    const nextMp: i32 = mp.get() - 20;
    mp.set(nextMp < 0 ? 100 : nextMp);
    score.set(score.get() + 500);
  }
  gFrameTick = gFrameTick + 10;
  encodeHudOverlayFrame(gHudViewId, gFrameTick, gHpCached, gMpCached);
  hostFlushCmds();
  return hp.get();
}
