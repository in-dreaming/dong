// SPDX-License-Identifier: MIT
// Regression test: 1,000-frame zero-copy, zero-GC Direct Draw loop via ScratchSpan<u8>
// verified statically by @no_alloc @no_gc in both VM (.tbc) and AOT (hot-dll).

import {
  Document,
  ddFlushScratch,
  ddWriteCircleVec,
  ddWriteClear,
  ddWriteRectVec,
  ddWriteTextInt,
  hostDefaultViewId,
  packRgba,
  registerApp,
  setFrameHandler,
} from "@dong/ui";

let gViewId: u32 = 1;
let gFramesRun: u32 = 0;

@no_alloc
@no_gc
export function encodeZeroGcTestFrame(viewId: u32, frameIdx: u32): u32 {
  return withScratch((arena: ScratchArena): u32 => {
    const scratch: ScratchSpan<u8> = arena.allocSpan<u8>(1024);
    const w: ByteWriter = byteWriter(scratch);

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
    const written: u32 = w.offset;
    ddFlushScratch(viewId, scratch, written);
    return written;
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
