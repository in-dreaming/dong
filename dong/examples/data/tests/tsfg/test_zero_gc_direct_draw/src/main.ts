// SPDX-License-Identifier: MIT
// Regression test: 1,000-frame zero-copy, zero-GC Direct Draw loop via ScratchByteWriter
// and stateless scratchWrite* intrinsics verified statically by @no_alloc @no_gc in VM & AOT.

import {
  CMD_OVERLAY_CLEAR,
  CMD_OVERLAY_RECT,
  CMD_OVERLAY_TEXT,
  Document,
  ddFlushScratch,
  ddWriteCircleVec,
  ddWriteClear,
  ddWriteRectVec,
  ddWriteText,
  ddWriteTextInt,
  hostDefaultViewId,
  packRgba,
  registerApp,
  setFrameHandler,
} from "@dong/ui";

let gViewId: u32 = 1;
let gFramesRun: u32 = 0;

// Hoisted module-level strings (allocated once in $moduleInit so hot loop has 0 GenGc allocs)
const LABEL_RC3_UTF8: string = "RC3 UTF8";
const LABEL_DISCARD: string = "discard";
const LABEL_STATELESS: string = "RC3-Stateless";

@no_alloc
@no_gc
export function encodeZeroGcTestFrame(viewId: u32, frameIdx: u32): u32 {
  return withScratch((arena: ScratchArena): u32 => {
    const scratch: ScratchSpan<u8> = arena.allocSpan<u8>(1024);
    const w: ScratchByteWriter = scratchByteWriter(scratch);

    ddWriteClear(w);
    const base: Vec2f = vec2f(60.0, 90.0);
    const t: f32 = toF32(frameIdx % 360);

    for (let i: u32 = 0; i < 12; i = i + 1) {
      const fi: f32 = toF32(i);
      const pos: Vec2f = vecAdd(base, vec2f(fi * 56.0, 24.0 + toF32(Math.sin(toF64(t * 0.05 + fi * 0.4))) * 22.0));
      const size: Vec2f = vec2f(44.0, 28.0);
      const col: u32 = packRgba(wrapU8(40 + i * 16), wrapU8(180), wrapU8(255 - i * 14), 240);
      ddWriteRectVec(w, pos, size, 6.0, col);
      ddWriteCircleVec(w, vecAdd(pos, vec2f(22.0, 52.0)), 10.0, packRgba(74, 222, 128, 230));
    }

    ddWriteTextInt(w, 60.0, 220.0, 20.0, packRgba(250, 204, 21, 255), toI32(frameIdx), false);
    ddWriteText(w, 200.0, 220.0, 16.0, packRgba(125, 211, 252, 255), LABEL_RC3_UTF8);
    const written: u32 = w.offset;
    ddFlushScratch(viewId, scratch, written);
    return written;
  });
}

/**
 * Exercises RC3 ScratchByteWriter.reset() + writeUtf8() and stateless scratchWrite* intrinsics
 * (scratchWriteU8 / U16LE / U32LE / F32LE / Utf8) with 0 GenGc allocations.
 */
@no_alloc
@no_gc
export function encodeStatelessScratchFrame(viewId: u32, frameIdx: u32): u32 {
  return withScratch((arena: ScratchArena): u32 => {
    const scratch: ScratchSpan<u8> = arena.allocSpan<u8>(256);

    // Phase 1: Verify ScratchByteWriter reset() + writeUtf8()
    {
      const w: ScratchByteWriter = scratchByteWriter(scratch);
      ddWriteClear(w);
      ddWriteText(w, 12.0, 12.0, 14.0, packRgba(255, 255, 255, 255), LABEL_DISCARD);
      w.reset();
      if (w.offset !== 0) {
        return 0;
      }
    }

    // Phase 2: Stateless scratchWrite* direct binary batch encoding
    let off: u32 = 0;
    off = scratchWriteU8(scratch, off, CMD_OVERLAY_CLEAR);
    off = scratchWriteU8(scratch, off, CMD_OVERLAY_RECT);
    off = scratchWriteF32LE(scratch, off, 20.0 + toF32(frameIdx % 40));
    off = scratchWriteF32LE(scratch, off, 40.0);
    off = scratchWriteF32LE(scratch, off, 120.0);
    off = scratchWriteF32LE(scratch, off, 32.0);
    off = scratchWriteF32LE(scratch, off, 4.0);
    off = scratchWriteU32LE(scratch, off, packRgba(56, 189, 248, 230));

    off = scratchWriteU8(scratch, off, CMD_OVERLAY_TEXT);
    off = scratchWriteF32LE(scratch, off, 28.0);
    off = scratchWriteF32LE(scratch, off, 48.0);
    off = scratchWriteF32LE(scratch, off, 14.0);
    off = scratchWriteU32LE(scratch, off, packRgba(255, 255, 255, 255));
    const lenOff: u32 = off;
    off = scratchWriteU16LE(scratch, off, 0);
    const utf8Len: u32 = scratchWriteUtf8(scratch, off, LABEL_STATELESS);
    scratchWriteU16LE(scratch, lenOff, toU16(utf8Len));
    off = off + utf8Len;

    ddFlushScratch(viewId, scratch, off);
    return off;
  });
}

function onZeroGcFrame(viewId: u32, _dtMs: f32): void {
  gFramesRun = gFramesRun + 1;
  encodeZeroGcTestFrame(viewId, gFramesRun);
}

export function main(): i32 {
  registerApp((doc: Document): void => {
    gViewId = doc.viewId;
    doc.mustById("summary").setText("Zero-GC Direct Draw Ready");
    setFrameHandler(onZeroGcFrame);
    encodeZeroGcTestFrame(gViewId, 0);
  });
  return 0;
}

export function runZeroGcFrames(count: i32): i32 {
  const n: u32 = count > 0 ? toU32(count) : 1000;
  const vid: u32 = gViewId > 0 ? gViewId : hostDefaultViewId();
  let totalBytes: u32 = 0;
  for (let i: u32 = 0; i < n; i = i + 1) {
    gFramesRun = gFramesRun + 1;
    totalBytes = totalBytes + encodeZeroGcTestFrame(vid, gFramesRun);
  }
  return toI32(totalBytes);
}

export function runScratchWriteAndResetFrames(count: i32): i32 {
  const n: u32 = count > 0 ? toU32(count) : 1000;
  const vid: u32 = gViewId > 0 ? gViewId : hostDefaultViewId();
  let totalBytes: u32 = 0;
  for (let i: u32 = 0; i < n; i = i + 1) {
    gFramesRun = gFramesRun + 1;
    totalBytes = totalBytes + encodeStatelessScratchFrame(vid, gFramesRun);
  }
  return toI32(totalBytes);
}
