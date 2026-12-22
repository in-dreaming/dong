// SPDX-License-Identifier: MIT
/**
 * Minimal zero-FS `wasi_snapshot_preview1` shim for Dong Wasm reactor binaries.
 * Always refreshes typed-array views via `LinearMemoryView` so `memory.grow`
 * never leaves stale detached ArrayBuffer views.
 */

import { LinearMemoryView, decodeUtf8Bytes } from "./tsfg-host.mjs";

const WASI_ESUCCESS = 0;
const WASI_EBADF = 8;
const WASI_EINVAL = 28;
const WASI_ESPIPE = 29;
const WASI_CLOCK_REALTIME = 0;
const WASI_CLOCK_MONOTONIC = 1;

export class WasiExitError extends Error {
  /** @param {number} exitCode */
  constructor(exitCode) {
    super(`WASI proc_exit(${exitCode})`);
    this.name = "WasiExitError";
    this.exitCode = exitCode | 0;
  }
}

/**
 * @param {LinearMemoryView} memoryView
 * @param {object} [options]
 * @param {() => bigint} [options.monotonicNowNs]
 * @param {() => bigint} [options.realtimeNowNs]
 * @param {(text: string) => void} [options.onStdout]
 * @param {(text: string) => void} [options.onStderr]
 * @param {(code: number) => void} [options.onExit]
 * @param {(dst: Uint8Array) => void} [options.fillRandom]
 * @param {Record<string, any>} [options.env]
 */
export function createWasiShim(memoryView, options = {}) {
  const env = options.env || globalThis;
  const monotonicNow = options.monotonicNowNs || (() => {
    if (env.performance && typeof env.performance.now === "function") {
      const ms = Math.max(0, env.performance.now());
      const whole = Math.trunc(ms);
      return BigInt(whole) * 1_000_000n + BigInt(Math.trunc((ms - whole) * 1_000_000));
    }
    return BigInt(Date.now()) * 1_000_000n;
  });
  const realtimeNow = options.realtimeNowNs || (() => BigInt(Date.now()) * 1_000_000n);
  const onStdout = options.onStdout || ((s) => env.console?.log?.(s));
  const onStderr = options.onStderr || ((s) => env.console?.error?.(s));
  let prngState = BigInt.asUintN(64, BigInt(Date.now()) ^ 0x9e3779b97f4a7c15n);

  function fillRandomBytes(dst) {
    if (typeof options.fillRandom === "function") {
      options.fillRandom(dst);
      return;
    }
    if (env.crypto && typeof env.crypto.getRandomValues === "function") {
      for (let off = 0; off < dst.byteLength; off += 65536) {
        const take = Math.min(65536, dst.byteLength - off);
        env.crypto.getRandomValues(dst.subarray(off, off + take));
      }
      return;
    }
    for (let i = 0; i < dst.byteLength; i += 1) {
      prngState = BigInt.asUintN(64, prngState + 0x9e3779b97f4a7c15n);
      let z = BigInt.asUintN(64, (prngState ^ (prngState >> 30n)) * 0xbf58476d1ce4e5b9n);
      z = BigInt.asUintN(64, (z ^ (z >> 27n)) * 0x94d049bb133111ebn);
      dst[i] = Number((z ^ (z >> 31n)) & 0xffn);
    }
  }

  return {
    clock_time_get(clockId, _precision, outPtr) {
      const id = clockId >>> 0;
      let ns;
      if (id === WASI_CLOCK_REALTIME) ns = realtimeNow();
      else if (id === WASI_CLOCK_MONOTONIC || id === 2 || id === 3) ns = monotonicNow();
      else return WASI_EINVAL;
      memoryView.dv().setBigUint64(outPtr >>> 0, BigInt.asUintN(64, ns), true);
      return WASI_ESUCCESS;
    },

    fd_write(fd, iovsPtr, iovsLen, nwrittenPtr) {
      const f = fd | 0;
      if (f !== 1 && f !== 2) return WASI_EBADF;
      const dv = memoryView.dv();
      const u8 = memoryView.u8();
      let total = 0;
      const parts = [];
      for (let i = 0; i < (iovsLen >>> 0); i += 1) {
        const base = (iovsPtr >>> 0) + i * 8;
        const ptr = dv.getUint32(base, true);
        const len = dv.getUint32(base + 4, true);
        if (len > 0) {
          parts.push(decodeUtf8Bytes(u8.subarray(ptr, ptr + len)));
          total += len;
        }
      }
      dv.setUint32(nwrittenPtr >>> 0, total >>> 0, true);
      if (parts.length > 0) {
        const msg = parts.join("");
        if (f === 1) onStdout(msg);
        else onStderr(msg);
      }
      return WASI_ESUCCESS;
    },

    fd_seek(fd, _offset, _whence, newOffsetPtr) {
      const f = fd | 0;
      memoryView.dv().setBigUint64(newOffsetPtr >>> 0, 0n, true);
      return f >= 0 && f <= 2 ? WASI_ESPIPE : WASI_EBADF;
    },

    fd_close(fd) {
      const f = fd | 0;
      return f >= 0 && f <= 2 ? WASI_ESUCCESS : WASI_EBADF;
    },

    fd_read(fd, _iovsPtr, _iovsLen, nreadPtr) {
      const f = fd | 0;
      memoryView.dv().setUint32(nreadPtr >>> 0, 0, true);
      return f >= 0 && f <= 2 ? WASI_ESUCCESS : WASI_EBADF;
    },

    fd_fdstat_get(fd, statPtr) {
      if ((fd | 0) < 0 || (fd | 0) > 2) return WASI_EBADF;
      const p = statPtr >>> 0;
      memoryView.u8().fill(0, p, p + 24);
      memoryView.u8()[p] = 2; // FILETYPE_CHARACTER_DEVICE
      return WASI_ESUCCESS;
    },

    fd_fdstat_set_flags() {
      return WASI_EBADF;
    },

    fd_prestat_get() {
      return WASI_EBADF;
    },

    fd_prestat_dir_name() {
      return WASI_EBADF;
    },

    path_open() {
      return WASI_EBADF;
    },

    environ_sizes_get(countPtr, bufSizePtr) {
      const dv = memoryView.dv();
      dv.setUint32(countPtr >>> 0, 0, true);
      dv.setUint32(bufSizePtr >>> 0, 0, true);
      return WASI_ESUCCESS;
    },

    environ_get() {
      return WASI_ESUCCESS;
    },

    args_sizes_get(argcPtr, argvBufSizePtr) {
      const dv = memoryView.dv();
      dv.setUint32(argcPtr >>> 0, 0, true);
      dv.setUint32(argvBufSizePtr >>> 0, 0, true);
      return WASI_ESUCCESS;
    },

    args_get() {
      return WASI_ESUCCESS;
    },

    proc_exit(code) {
      const c = code | 0;
      if (typeof options.onExit === "function") options.onExit(c);
      throw new WasiExitError(c);
    },

    random_get(bufPtr, bufLen) {
      const p = bufPtr >>> 0;
      const n = bufLen >>> 0;
      if (n === 0) return WASI_ESUCCESS;
      const u8 = memoryView.u8();
      if (p + n > u8.byteLength) return WASI_EINVAL;
      const tmp = new Uint8Array(n);
      fillRandomBytes(tmp);
      memoryView.u8().set(tmp, p);
      return WASI_ESUCCESS;
    },
  };
}
