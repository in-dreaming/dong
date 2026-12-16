// SPDX-License-Identifier: MIT
/**
 * `tsfg_host` Wasm import bridge and auto-refreshing `LinearMemoryView`.
 *
 * Implements the `tsfg_web_host_v1` contract (`monotonic_now_ns`, `fill_entropy`,
 * `on_memory_grow`, `log_write`, `on_trap`, plus optional shared-threading hooks)
 * with bit-exact SplitMix64 entropy parity and safe `memory.grow` view refresh.
 */

export const TSFG_WEB_ABI_VERSION = 1;
export const TSFG_CAPABILITY_DENIED = -100;

export const TSFG_TRAP_NAMES = Object.freeze({
  0: "none",
  1: "r01-t-fuel",
  2: "r01-t-depth",
  3: "r01-t-divide-zero",
  4: "r01-t-bounds",
  5: "r01-t-borrow-conflict",
  6: "r01-t-span-expired",
  7: "r01-t-span-readonly",
  8: "r01-t-span-escape",
  9: "r01-t-undefined-numeric",
  10: "r01-t-tdz",
  11: "r01-t-narrow",
  12: "r05-execution-abort-oom",
  13: "r01-t-invalid-handle",
  14: "r01-t-remainder-zero",
  15: "r01-t-shift-count",
  16: "r01-t-invalid-utf8",
  17: "r01-t-capability-denied",
});

const HAS_SHARED_ARRAY_BUFFER = typeof SharedArrayBuffer !== "undefined";
const TEXT_DECODER = typeof TextDecoder !== "undefined" ? new TextDecoder("utf-8") : null;
const TEXT_ENCODER = typeof TextEncoder !== "undefined" ? new TextEncoder() : null;

function isSharedBuffer(buf) {
  return HAS_SHARED_ARRAY_BUFFER && buf instanceof SharedArrayBuffer;
}

/**
 * Pure-JS fallback UTF-8 encoder for environments without `TextEncoder`.
 * @param {string} str
 * @returns {Uint8Array}
 */
export function encodeUtf8(str) {
  if (TEXT_ENCODER) return TEXT_ENCODER.encode(str);
  const out = [];
  for (let i = 0; i < str.length; i += 1) {
    let cp = str.charCodeAt(i);
    if (cp >= 0xd800 && cp <= 0xdbff) {
      const next = i + 1 < str.length ? str.charCodeAt(i + 1) : 0;
      if (next >= 0xdc00 && next <= 0xdfff) {
        cp = 0x10000 + ((cp - 0xd800) << 10) + (next - 0xdc00);
        i += 1;
      } else {
        cp = 0xfffd;
      }
    } else if (cp >= 0xdc00 && cp <= 0xdfff) {
      cp = 0xfffd;
    }
    if (cp < 0x80) {
      out.push(cp);
    } else if (cp < 0x800) {
      out.push(0xc0 | (cp >> 6), 0x80 | (cp & 0x3f));
    } else if (cp < 0x10000) {
      out.push(0xe0 | (cp >> 12), 0x80 | ((cp >> 6) & 0x3f), 0x80 | (cp & 0x3f));
    } else {
      out.push(
        0xf0 | (cp >> 18),
        0x80 | ((cp >> 12) & 0x3f),
        0x80 | ((cp >> 6) & 0x3f),
        0x80 | (cp & 0x3f),
      );
    }
  }
  return new Uint8Array(out);
}

/**
 * Pure-JS chunked UTF-8 decoder (SAB-safe and stack-safe for >65 KB strings).
 * @param {Uint8Array} bytes
 * @returns {string}
 */
export function decodeUtf8Bytes(bytes) {
  if (bytes.byteLength === 0) return "";
  if (TEXT_DECODER) {
    const view = isSharedBuffer(bytes.buffer) ? bytes.slice() : bytes;
    return TEXT_DECODER.decode(view);
  }
  let res = "";
  const chunk = [];
  for (let i = 0; i < bytes.length;) {
    const b0 = bytes[i++];
    if (b0 < 0x80) {
      chunk.push(b0);
    } else if (b0 >= 0xc2 && b0 <= 0xdf && i < bytes.length && (bytes[i] & 0xc0) === 0x80) {
      chunk.push(((b0 & 0x1f) << 6) | (bytes[i++] & 0x3f));
    } else if (
      b0 >= 0xe0 && b0 <= 0xef &&
      i + 1 < bytes.length &&
      (bytes[i] & 0xc0) === 0x80 &&
      (bytes[i + 1] & 0xc0) === 0x80 &&
      !(b0 === 0xe0 && bytes[i] < 0xa0) &&
      !(b0 === 0xed && bytes[i] >= 0xa0)
    ) {
      chunk.push(((b0 & 0x0f) << 12) | ((bytes[i++] & 0x3f) << 6) | (bytes[i++] & 0x3f));
    } else if (
      b0 >= 0xf0 && b0 <= 0xf4 &&
      i + 2 < bytes.length &&
      (bytes[i] & 0xc0) === 0x80 &&
      (bytes[i + 1] & 0xc0) === 0x80 &&
      (bytes[i + 2] & 0xc0) === 0x80 &&
      !(b0 === 0xf0 && bytes[i] < 0x90) &&
      !(b0 === 0xf4 && bytes[i] >= 0x90)
    ) {
      const cp =
        ((b0 & 0x07) << 18) |
        ((bytes[i++] & 0x3f) << 12) |
        ((bytes[i++] & 0x3f) << 6) |
        (bytes[i++] & 0x3f);
      const off = cp - 0x10000;
      chunk.push(0xd800 + (off >> 10), 0xdc00 + (off & 0x3ff));
    } else {
      chunk.push(0xfffd);
    }
    if (chunk.length >= 4096) {
      res += String.fromCharCode.apply(null, chunk);
      chunk.length = 0;
    }
  }
  return chunk.length ? res + String.fromCharCode.apply(null, chunk) : res;
}

/**
 * Normalizes strings, ArrayBuffers, or TypedArrays into a `Uint8Array`.
 * @param {Uint8Array | ArrayBuffer | ArrayBufferView | ArrayLike<number> | string} data
 * @returns {Uint8Array}
 */
export function toUint8Array(data) {
  if (typeof data === "string") return encodeUtf8(data);
  if (data instanceof Uint8Array) return data;
  if (data instanceof ArrayBuffer) return new Uint8Array(data);
  if (ArrayBuffer.isView(data)) {
    return new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
  }
  return new Uint8Array(data);
}

/**
 * Auto-refreshing typed-array view over `WebAssembly.Memory`.
 * Automatically rebuilds views whenever `memory.buffer` identity or byteLength changes
 * after `memory.grow` (whether grown by `wasi-libc` sbrk or `tsfg` allocator).
 */
export class LinearMemoryView {
  /**
   * @param {WebAssembly.Memory | null} [memory]
   * @param {((oldPages: number, newPages: number) => void) | null} [onGrow]
   */
  constructor(memory = null, onGrow = null) {
    /** @type {WebAssembly.Memory | null} */
    this._memory = memory;
    /** @type {ArrayBufferLike | null} */
    this._buffer = null;
    this._byteLength = 0;
    /** @type {Uint8Array | null} */
    this._u8 = null;
    /** @type {Int32Array | null} */
    this._i32 = null;
    /** @type {Uint32Array | null} */
    this._u32 = null;
    /** @type {Float32Array | null} */
    this._f32 = null;
    /** @type {DataView | null} */
    this._dv = null;
    this._onGrow = onGrow;
    this.growCount = 0;
    this.lastOldPages = 0;
    this.lastNewPages = 0;
    if (memory) this._rebuild();
  }

  /** @param {WebAssembly.Memory} memory */
  attachMemory(memory) {
    this._memory = memory;
    this._rebuild();
  }

  get memory() {
    return this._memory;
  }

  get isShared() {
    return this._memory ? isSharedBuffer(this._memory.buffer) : false;
  }

  get byteLength() {
    this._ensureFresh();
    return this._byteLength;
  }

  _rebuild() {
    if (!this._memory) {
      throw new Error("WebAssembly.Memory is not attached");
    }
    const buf = this._memory.buffer;
    this._buffer = buf;
    this._byteLength = buf.byteLength;
    this._u8 = new Uint8Array(buf);
    this._i32 = new Int32Array(buf);
    this._u32 = new Uint32Array(buf);
    this._f32 = new Float32Array(buf);
    this._dv = new DataView(buf);
  }

  _ensureFresh() {
    if (!this._memory) {
      throw new Error("WebAssembly.Memory is not attached");
    }
    const buf = this._memory.buffer;
    if (buf !== this._buffer || buf.byteLength !== this._byteLength) {
      this._rebuild();
    }
  }

  /**
   * Called by `tsfg_host.on_memory_grow(oldPages, newPages)`.
   * @param {number} oldPages
   * @param {number} newPages
   */
  refresh(oldPages, newPages) {
    this.growCount += 1;
    this.lastOldPages = oldPages >>> 0;
    this.lastNewPages = newPages >>> 0;
    if (this._memory) this._rebuild();
    if (typeof this._onGrow === "function") {
      this._onGrow(this.lastOldPages, this.lastNewPages);
    }
  }

  /** @returns {Uint8Array} */
  u8() {
    this._ensureFresh();
    return /** @type {Uint8Array} */ (this._u8);
  }

  /** @returns {Int32Array} */
  i32() {
    this._ensureFresh();
    return /** @type {Int32Array} */ (this._i32);
  }

  /** @returns {Uint32Array} */
  u32() {
    this._ensureFresh();
    return /** @type {Uint32Array} */ (this._u32);
  }

  /** @returns {Float32Array} */
  f32() {
    this._ensureFresh();
    return /** @type {Float32Array} */ (this._f32);
  }

  /** @returns {DataView} */
  dv() {
    this._ensureFresh();
    return /** @type {DataView} */ (this._dv);
  }

  /**
   * @param {number} ptr
   * @param {number} len
   * @returns {string}
   */
  readUtf8(ptr, len) {
    const p = ptr >>> 0;
    const n = len >>> 0;
    if (n === 0) return "";
    const u8 = this.u8();
    if (p + n > u8.byteLength) {
      throw new RangeError(`readUtf8 out of bounds: [${p}, ${p + n}) > ${u8.byteLength}`);
    }
    return decodeUtf8Bytes(u8.subarray(p, p + n));
  }

  /**
   * @param {number} ptr
   * @param {number} [maxBytes]
   * @returns {string}
   */
  readCString(ptr, maxBytes = 4096) {
    const p = ptr >>> 0;
    if (p === 0) return "";
    const u8 = this.u8();
    const limit = Math.min(u8.byteLength, p + maxBytes);
    let end = p;
    while (end < limit && u8[end] !== 0) end += 1;
    return decodeUtf8Bytes(u8.subarray(p, end));
  }

  /**
   * @param {number} ptr
   * @param {Uint8Array | ArrayBuffer | ArrayBufferView | string} data
   * @returns {number}
   */
  writeBytes(ptr, data) {
    const src = toUint8Array(data);
    const p = ptr >>> 0;
    const u8 = this.u8();
    if (p + src.byteLength > u8.byteLength) {
      throw new RangeError(`writeBytes out of bounds: [${p}, ${p + src.byteLength}) > ${u8.byteLength}`);
    }
    u8.set(src, p);
    return src.byteLength;
  }
}

/**
 * Allocates linear memory using `dong_web_alloc` (or `malloc` / `tsfg_web_alloc`).
 * @param {Record<string, any>} exports
 * @param {number} size
 * @param {number} [align]
 * @returns {{ ptr: number, size: number, align: number, free: () => void }}
 */
export function allocWasmMemory(exports, size, align = 8) {
  const allocSize = Math.max(1, size >>> 0);
  let ptr = 0;
  let freeFn = null;
  if (typeof exports.dong_web_alloc === "function") {
    ptr = exports.dong_web_alloc(allocSize) >>> 0;
    freeFn = () => exports.dong_web_free(ptr);
  } else if (typeof exports.tsfg_web_alloc === "function") {
    ptr = exports.tsfg_web_alloc(allocSize, align >>> 0) >>> 0;
    freeFn = () => exports.tsfg_web_free(ptr, allocSize, align >>> 0);
  } else if (typeof exports.malloc === "function") {
    ptr = exports.malloc(allocSize) >>> 0;
    freeFn = () => exports.free(ptr);
  } else {
    throw new Error("Wasm exports missing allocator (dong_web_alloc / malloc)");
  }
  if (ptr === 0) {
    throw new Error(`Wasm allocation failed for ${allocSize} bytes`);
  }
  let freed = false;
  return {
    ptr,
    size: allocSize,
    align,
    free() {
      if (!freed) {
        freed = true;
        freeFn();
      }
    },
  };
}

/**
 * Allocates temporary linear memory, writes `data` (or zeroes `size` bytes), runs `fn(ptr, len)`,
 * and guarantees `free()` in `finally`.
 * @template T
 * @param {Record<string, any>} exports
 * @param {LinearMemoryView} memoryView
 * @param {number | Uint8Array | ArrayBuffer | ArrayBufferView | string} sizeOrData
 * @param {(ptr: number, len: number) => T} fn
 * @returns {T}
 */
export function withWasmBytes(exports, memoryView, sizeOrData, fn) {
  if (typeof sizeOrData === "number") {
    const size = sizeOrData >>> 0;
    const alloc = allocWasmMemory(exports, size, 8);
    try {
      if (size > 0) {
        memoryView.u8().fill(0, alloc.ptr, alloc.ptr + size);
      }
      return fn(alloc.ptr, size);
    } finally {
      alloc.free();
    }
  }
  const bytes = toUint8Array(sizeOrData);
  const alloc = allocWasmMemory(exports, bytes.byteLength, 8);
  try {
    if (bytes.byteLength > 0) {
      memoryView.writeBytes(alloc.ptr, bytes);
    }
    return fn(alloc.ptr, bytes.byteLength);
  } finally {
    alloc.free();
  }
}

/**
 * Allocates a NUL-terminated UTF-8 C string in Wasm memory for the duration of `fn(ptr, byteLen)`.
 * @template T
 * @param {Record<string, any>} exports
 * @param {LinearMemoryView} memoryView
 * @param {string} str
 * @param {(ptr: number, byteLen: number) => T} fn
 * @returns {T}
 */
export function withWasmCString(exports, memoryView, str, fn) {
  const encoded = encodeUtf8(str);
  const buf = new Uint8Array(encoded.byteLength + 1);
  buf.set(encoded, 0);
  buf[encoded.byteLength] = 0;
  return withWasmBytes(exports, memoryView, buf, (ptr) => fn(ptr, encoded.byteLength));
}

function splitMix64Step(state) {
  const s = BigInt.asUintN(64, state + 0x9e3779b97f4a7c15n);
  let z = BigInt.asUintN(64, (s ^ (s >> 30n)) * 0xbf58476d1ce4e5b9n);
  z = BigInt.asUintN(64, (z ^ (z >> 27n)) * 0x94d049bb133111ebn);
  z = z ^ (z >> 31n);
  return { state: s, byte: Number(z & 0xffn) };
}

function createDeterministicPrng(seed) {
  let state = BigInt.asUintN(64, BigInt(seed));
  return () => {
    const r = splitMix64Step(state);
    state = r.state;
    return r.byte;
  };
}

function scaledDeltaToNs(delta, scaleNum, scaleBig) {
  const clamped = delta > 0 ? delta : 0;
  const whole = Math.trunc(clamped);
  const frac = clamped - whole;
  return BigInt(whole) * scaleBig + BigInt(Math.trunc(frac * scaleNum));
}

/**
 * Default monotonic nanosecond clock adapter.
 * @param {Record<string, any>} [env]
 * @returns {() => bigint}
 */
export function createMonotonicClock(env = globalThis) {
  if (typeof env.process !== "undefined" && typeof env.process?.hrtime?.bigint === "function") {
    const hr = env.process.hrtime;
    return () => hr.bigint();
  }
  if (env.performance && typeof env.performance.now === "function") {
    const perf = env.performance;
    return () => scaledDeltaToNs(perf.now(), 1_000_000, 1_000_000n);
  }
  return () => BigInt(Date.now()) * 1_000_000n;
}

const DEFAULT_MAX_LOG_ENTRIES = 1024;
const DEFAULT_MAX_TRAP_ENTRIES = 1024;

/**
 * Creates the `tsfg_host` Wasm import namespace + auto-refreshing `LinearMemoryView`.
 * @param {object} [options]
 * @param {WebAssembly.Memory | null} [options.memory]
 * @param {Record<string, any>} [options.env]
 * @param {() => bigint} [options.monotonicNowNs]
 * @param {boolean | { startNs?: bigint | number, stepNs?: bigint | number }} [options.deterministicClock]
 * @param {bigint | number} [options.entropySeed]
 * @param {(dst: Uint8Array) => number} [options.fillEntropy]
 * @param {(level: number, message: string, timestampNs: bigint) => void} [options.onLog]
 * @param {(trap: { trapCode: number, trapName: string, message: string, timestampNs: bigint }) => void} [options.onTrap]
 * @param {(oldPages: number, newPages: number) => void} [options.onMemoryGrow]
 * @param {(taskCount: number, cbTableIdx: number, ctxPtr: number) => number} [options.dispatchAndWait]
 * @param {number} [options.maxLogEntries]
 * @param {number} [options.maxTrapEntries]
 */
export function createTsfgHost(options = {}) {
  const env = options.env || globalThis;
  const memoryView = options.memoryView instanceof LinearMemoryView
    ? options.memoryView
    : new LinearMemoryView(options.memory || null, options.onMemoryGrow || null);
  const maxLogs = options.maxLogEntries !== undefined ? Math.max(1, options.maxLogEntries | 0) : DEFAULT_MAX_LOG_ENTRIES;
  const maxTraps = options.maxTrapEntries !== undefined ? Math.max(1, options.maxTrapEntries | 0) : DEFAULT_MAX_TRAP_ENTRIES;

  let clockFn;
  if (typeof options.monotonicNowNs === "function") {
    const custom = options.monotonicNowNs;
    clockFn = () => BigInt(custom());
  } else if (options.deterministicClock) {
    const cfg = typeof options.deterministicClock === "object" ? options.deterministicClock : {};
    let current = BigInt(cfg.startNs ?? 0n);
    const step = BigInt(cfg.stepNs ?? 1000n);
    clockFn = () => {
      const v = current;
      current += step;
      return v;
    };
  } else {
    clockFn = createMonotonicClock(env);
  }

  const prngNextByte = options.entropySeed !== undefined ? createDeterministicPrng(options.entropySeed) : null;
  let fallbackState = null;

  /** @type {Array<{ level: number, message: string, timestampNs: bigint }>} */
  const logs = [];
  /** @type {Array<{ trapCode: number, trapName: string, message: string, timestampNs: bigint }>} */
  const traps = [];
  let lastTrap = null;
  let trapSeq = 0;

  const tsfgHost = {
    monotonic_now_ns() {
      return clockFn();
    },

    fill_entropy(ptr, len) {
      const p = ptr >>> 0;
      const n = len >>> 0;
      if (n === 0) return 0;
      let u8 = memoryView.u8();
      if (p + n > u8.byteLength) return -1;

      if (typeof options.fillEntropy === "function") {
        const tmp = new Uint8Array(n);
        const rc = options.fillEntropy(tmp) | 0;
        if (rc !== 0) return rc;
        u8 = memoryView.u8();
        if (p + n > u8.byteLength) return -1;
        u8.set(tmp, p);
        return 0;
      }

      if (prngNextByte) {
        for (let i = 0; i < n; i += 1) u8[p + i] = prngNextByte();
        return 0;
      }

      const cryptoApi = env.crypto;
      if (cryptoApi && typeof cryptoApi.getRandomValues === "function") {
        const chunkLen = Math.min(n, 65536);
        const tmp = new Uint8Array(chunkLen);
        let offset = 0;
        while (offset < n) {
          const take = Math.min(chunkLen, n - offset);
          const slice = take === chunkLen ? tmp : tmp.subarray(0, take);
          cryptoApi.getRandomValues(slice);
          u8 = memoryView.u8();
          if (p + offset + take > u8.byteLength) return -1;
          u8.set(slice, p + offset);
          offset += take;
        }
        return 0;
      }

      const tick = clockFn();
      fallbackState = fallbackState === null
        ? BigInt.asUintN(64, tick ^ 0x243f6a8885a308d3n)
        : BigInt.asUintN(64, fallbackState ^ (tick * 0x9e3779b97f4a7c15n));
      for (let i = 0; i < n; i += 1) {
        const r = splitMix64Step(fallbackState);
        fallbackState = r.state;
        u8[p + i] = r.byte;
      }
      return 0;
    },

    on_memory_grow(oldPages, newPages) {
      memoryView.refresh(oldPages >>> 0, newPages >>> 0);
    },

    log_write(level, ptr, len) {
      const entry = {
        level: level | 0,
        message: memoryView.readUtf8(ptr >>> 0, len >>> 0),
        timestampNs: clockFn(),
      };
      if (logs.length >= maxLogs) logs.splice(0, logs.length - maxLogs + 1);
      logs.push(entry);
      if (typeof options.onLog === "function") {
        options.onLog(entry.level, entry.message, entry.timestampNs);
      }
    },

    on_trap(trapCode, msgPtr, msgLen) {
      const code = trapCode | 0;
      trapSeq += 1;
      const trap = {
        trapCode: code,
        trapName: TSFG_TRAP_NAMES[code] || "unknown-trap",
        message: memoryView.readUtf8(msgPtr >>> 0, msgLen >>> 0),
        timestampNs: clockFn(),
      };
      lastTrap = trap;
      if (traps.length >= maxTraps) traps.splice(0, traps.length - maxTraps + 1);
      traps.push(trap);
      if (typeof options.onTrap === "function") {
        options.onTrap(trap);
      }
    },

    worker_dispatch_and_wait(taskCount, cbTableIdx, ctxPtr) {
      if (typeof options.dispatchAndWait === "function") {
        return options.dispatchAndWait(taskCount >>> 0, cbTableIdx >>> 0, ctxPtr >>> 0) | 0;
      }
      return -1;
    },

    worker_notify(addr, count) {
      if (typeof Atomics !== "undefined" && memoryView.isShared) {
        return Atomics.notify(memoryView.i32(), (addr >>> 0) >> 2, count >>> 0) | 0;
      }
      return 0;
    },

    worker_wait(addr, expected, timeoutNs) {
      if (typeof Atomics !== "undefined" && memoryView.isShared) {
        const ms = timeoutNs < 0n ? Infinity : Number(timeoutNs) / 1_000_000;
        const res = Atomics.wait(memoryView.i32(), (addr >>> 0) >> 2, expected | 0, ms);
        return res === "ok" ? 0 : res === "not-equal" ? 1 : 2;
      }
      return -1;
    },
  };

  return {
    memoryView,
    tsfgHost,
    imports: { tsfg_host: tsfgHost },
    clockFn,
    logs,
    traps,
    attachMemory(memory) {
      memoryView.attachMemory(memory);
    },
    clearLastTrap() {
      lastTrap = null;
    },
    get lastTrap() {
      return lastTrap;
    },
    get trapSeq() {
      return trapSeq;
    },
  };
}
