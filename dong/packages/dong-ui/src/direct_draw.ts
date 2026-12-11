// SPDX-License-Identifier: MIT
// Zero-GC Direct Draw batching API using ScratchByteWriter, Vec2f, and ScratchSpan<u8>.

import {
  CMD_OVERLAY_CIRCLE,
  CMD_OVERLAY_CLEAR,
  CMD_OVERLAY_RECT,
  CMD_OVERLAY_TEXT,
  cmdOverlayCircle,
  cmdOverlayClear,
  cmdOverlayRect,
  cmdOverlayText,
  hostDefaultViewId,
  hostFlushCmds,
  hostFlushScratch,
} from "./host";

/** Pack 8-bit channels into 0xRRGGBBAA wire format matching tsfg_cmd_protocol.h. */
@no_alloc
@no_gc
@no_host_io
export function packRgba(r: u8, g: u8, b: u8, a: u8): u32 {
  return (toU32(r) << 24) | (toU32(g) << 16) | (toU32(b) << 8) | toU32(a);
}

@no_alloc
@no_gc
@no_host_io
export function ddWriteClear(w: ScratchByteWriter): void {
  w.writeU8(CMD_OVERLAY_CLEAR);
}

@no_alloc
@no_gc
@no_host_io
export function ddWriteRect(
  w: ScratchByteWriter,
  x: f32,
  y: f32,
  width: f32,
  height: f32,
  radius: f32,
  rgba: u32,
): void {
  w.writeU8(CMD_OVERLAY_RECT);
  w.writeF32LE(x);
  w.writeF32LE(y);
  w.writeF32LE(width);
  w.writeF32LE(height);
  w.writeF32LE(radius);
  w.writeU32LE(rgba);
}

@no_alloc
@no_gc
@no_host_io
export function ddWriteRectVec(
  w: ScratchByteWriter,
  pos: Vec2f,
  size: Vec2f,
  radius: f32,
  rgba: u32,
): void {
  ddWriteRect(w, pos.x, pos.y, size.x, size.y, radius, rgba);
}

@no_alloc
@no_gc
@no_host_io
export function ddWriteCircle(
  w: ScratchByteWriter,
  cx: f32,
  cy: f32,
  radius: f32,
  rgba: u32,
): void {
  w.writeU8(CMD_OVERLAY_CIRCLE);
  w.writeF32LE(cx);
  w.writeF32LE(cy);
  w.writeF32LE(radius);
  w.writeU32LE(rgba);
}

@no_alloc
@no_gc
@no_host_io
export function ddWriteCircleVec(
  w: ScratchByteWriter,
  center: Vec2f,
  radius: f32,
  rgba: u32,
): void {
  ddWriteCircle(w, center.x, center.y, radius, rgba);
}

@no_alloc
@no_gc
@no_host_io
export function ddWriteTextBytes(
  w: ScratchByteWriter,
  x: f32,
  y: f32,
  fontSize: f32,
  rgba: u32,
  bytes: ReadScratchSpan<u8>,
  byteLen: u16,
): void {
  w.writeU8(CMD_OVERLAY_TEXT);
  w.writeF32LE(x);
  w.writeF32LE(y);
  w.writeF32LE(fontSize);
  w.writeU32LE(rgba);
  w.writeU16LE(byteLen);
  const n: u32 = toU32(byteLen);
  for (let i: u32 = 0; i < n; i = i + 1) {
    w.writeU8(bytes[i]);
  }
}

/**
 * Zero-GC ASCII integer renderer (e.g. floating damage numbers "-42", "+15", HUD counters).
 * Formats decimal digits in a ValueArena ScratchSpan<u8> and emits CMD_OVERLAY_TEXT with 0 GC allocs.
 */
@no_alloc
@no_gc
@no_host_io
export function ddWriteTextInt(
  w: ScratchByteWriter,
  x: f32,
  y: f32,
  fontSize: f32,
  rgba: u32,
  value: i32,
  showPlus: bool,
): void {
  withScratch((arena: ScratchArena): void => {
    const tmp: ScratchSpan<u8> = arena.allocSpan<u8>(16);
    let len: u32 = 0;
    let isNeg: bool = false;
    let mag: u32 = 0;
    if (value < 0) {
      isNeg = true;
      mag = wrapU32(0 - value);
    } else {
      mag = toU32(value);
    }

    if (mag === 0) {
      tmp[0] = 48; // '0'
      len = 1;
    } else {
      while (mag > 0 && len < 14) {
        const digit: u32 = mag % 10;
        tmp[len] = wrapU8(48 + digit);
        len = len + 1;
        mag = mag / 10;
      }
    }

    const totalLen: u32 = len + ((isNeg || showPlus) ? 1 : 0);
    w.writeU8(CMD_OVERLAY_TEXT);
    w.writeF32LE(x);
    w.writeF32LE(y);
    w.writeF32LE(fontSize);
    w.writeU32LE(rgba);
    w.writeU16LE(toU16(totalLen));
    if (isNeg) {
      w.writeU8(45); // '-'
    } else if (showPlus) {
      w.writeU8(43); // '+'
    }
    let idx: u32 = len;
    while (idx > 0) {
      idx = idx - 1;
      w.writeU8(tmp[idx]);
    }
  });
}

@no_alloc
@no_gc
@no_host_io
export function ddWriteText(
  w: ScratchByteWriter,
  x: f32,
  y: f32,
  fontSize: f32,
  rgba: u32,
  text: string,
): void {
  const startPos: u32 = w.offset;
  w.writeU8(CMD_OVERLAY_TEXT);
  w.writeF32LE(x);
  w.writeF32LE(y);
  w.writeF32LE(fontSize);
  w.writeU32LE(rgba);
  const lenPos: u32 = w.offset;
  w.writeU16LE(0);
  const written: u32 = w.writeUtf8(text);
  if (written > 65535) {
    w.seek(startPos);
    return;
  }
  const endPos: u32 = w.offset;
  w.seek(lenPos);
  w.writeU16LE(toU16(written));
  w.seek(endPos);
}

/**
 * Zero-copy, zero-GC Direct Draw flush from a ValueArena ScratchSpan<u8>.
 * Decodes directly in C++ without copying into a managed `u8[]` array.
 */
@no_alloc
@no_gc
export function ddFlushScratch(viewId: u32, buf: ReadScratchSpan<u8>, byteLen: u32): u32 {
  return hostFlushScratch(viewId, buf, byteLen);
}

export class DirectDraw {
  readonly viewId: u32;

  constructor(viewId: u32) {
    this.viewId = viewId;
  }

  clear(): DirectDraw {
    cmdOverlayClear(this.viewId);
    return this;
  }

  rect(x: f32, y: f32, width: f32, height: f32, radius: f32, rgba: u32): DirectDraw {
    cmdOverlayRect(this.viewId, x, y, width, height, radius, rgba);
    return this;
  }

  rectVec(pos: Vec2f, size: Vec2f, radius: f32, rgba: u32): DirectDraw {
    cmdOverlayRect(this.viewId, pos.x, pos.y, size.x, size.y, radius, rgba);
    return this;
  }

  circle(cx: f32, cy: f32, radius: f32, rgba: u32): DirectDraw {
    cmdOverlayCircle(this.viewId, cx, cy, radius, rgba);
    return this;
  }

  circleVec(center: Vec2f, radius: f32, rgba: u32): DirectDraw {
    cmdOverlayCircle(this.viewId, center.x, center.y, radius, rgba);
    return this;
  }

  text(x: f32, y: f32, fontSize: f32, rgba: u32, text: string): DirectDraw {
    cmdOverlayText(this.viewId, x, y, fontSize, rgba, text);
    return this;
  }

  flush(): void {
    hostFlushCmds();
  }

  flushScratch(buf: ReadScratchSpan<u8>, byteLen: u32): u32 {
    return hostFlushScratch(this.viewId, buf, byteLen);
  }
}

export function getDirectDraw(): DirectDraw {
  return new DirectDraw(hostDefaultViewId());
}
