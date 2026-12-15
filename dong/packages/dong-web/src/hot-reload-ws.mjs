// SPDX-License-Identifier: MIT
/**
 * Development WebSocket hot-reload client for `@dong/web`.
 *
 * Accepts binary `.tbc` / `.tpak` frames (raw `TSFGR05B` / `TPAK` payloads or
 * framed `[magic:4][nameLen:u16LE][nameUtf8][payload]`) as well as JSON envelopes
 * (`{ type: "tbc"|"tpak"|"html", moduleName?, base64?, html? }`).
 * Applies updates via `app.hotReloadTbc` / `app.mountTpak` and marks a quiescent
 * frame-end commit (`app.commitPendingHotReload`).
 */

import { decodeUtf8Bytes } from "./tsfg-host.mjs";

const MAGIC_TSFG_TBC = [0x54, 0x53, 0x46, 0x47]; // "TSFG" ("TSFGR05B")
const MAGIC_TPAK = [0x54, 0x50, 0x41, 0x4b];     // "TPAK"
const MAGIC_FRAMED_TBC = [0x54, 0x42, 0x43, 0x31]; // "TBC1"

function hasMagic(bytes, magic) {
  if (bytes.byteLength < magic.length) return false;
  for (let i = 0; i < magic.length; i += 1) {
    if (bytes[i] !== magic[i]) return false;
  }
  return true;
}

function decodeBase64(b64) {
  if (typeof atob === "function") {
    const bin = atob(b64);
    const out = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i += 1) out[i] = bin.charCodeAt(i);
    return out;
  }
  if (typeof Buffer !== "undefined") {
    return new Uint8Array(Buffer.from(b64, "base64"));
  }
  throw new Error("Base64 decoding unavailable in this runtime");
}

/**
 * Decodes a hot-reload message payload (binary or JSON string) into an action descriptor.
 * @param {ArrayBuffer | Uint8Array | string} data
 * @param {string} [defaultModuleName]
 */
export function parseHotReloadPayload(data, defaultModuleName = "main") {
  if (typeof data === "string") {
    const msg = JSON.parse(data);
    if (msg.type === "html" && typeof msg.html === "string") {
      return { kind: "html", html: msg.html };
    }
    if (msg.type === "tpak" && typeof msg.base64 === "string") {
      return { kind: "tpak", bytes: decodeBase64(msg.base64) };
    }
    if (msg.type === "tbc" && typeof msg.base64 === "string") {
      return { kind: "tbc", moduleName: msg.moduleName || defaultModuleName, bytes: decodeBase64(msg.base64) };
    }
    return null;
  }

  const bytes = data instanceof Uint8Array
    ? data
    : data instanceof ArrayBuffer
      ? new Uint8Array(data)
      : ArrayBuffer.isView(data)
        ? new Uint8Array(data.buffer, data.byteOffset, data.byteLength)
        : null;
  if (!bytes || bytes.byteLength < 4) return null;

  // Framed TBC1 packet: "TBC1" + u16LE nameLen + nameUtf8 + raw .tbc bytes
  if (hasMagic(bytes, MAGIC_FRAMED_TBC) && bytes.byteLength >= 6) {
    const nameLen = bytes[4] | (bytes[5] << 8);
    if (6 + nameLen <= bytes.byteLength) {
      const moduleName = nameLen > 0 ? decodeUtf8Bytes(bytes.subarray(6, 6 + nameLen)) : defaultModuleName;
      return { kind: "tbc", moduleName, bytes: bytes.subarray(6 + nameLen) };
    }
  }

  if (hasMagic(bytes, MAGIC_TPAK)) {
    return { kind: "tpak", bytes };
  }

  if (hasMagic(bytes, MAGIC_TSFG_TBC)) {
    return { kind: "tbc", moduleName: defaultModuleName, bytes };
  }

  return null;
}

/**
 * Connects a dev WebSocket listener to push `.tbc` / `.tpak` / HTML updates into a Dong Web app.
 *
 * @param {object} options
 * @param {string} options.url
 * @param {{
 *   hotReloadTbc: (moduleName: string, bytes: Uint8Array) => number,
 *   mountTpak: (bytes: Uint8Array) => { status: number, epoch: bigint },
 *   loadHtml?: (html: string) => number,
 *   commitPendingHotReload?: () => number,
 * }} options.app
 * @param {string} [options.defaultModuleName]
 * @param {boolean} [options.commitImmediately]
 * @param {typeof WebSocket} [options.WebSocketImpl]
 * @param {(event: { kind: string, status: number, moduleName?: string, epoch?: bigint }) => void} [options.onReload]
 * @param {(err: unknown) => void} [options.onError]
 * @param {number} [options.reconnectMs]
 */
export function connectDongHotReload(options) {
  const WS = options.WebSocketImpl || globalThis.WebSocket;
  if (typeof WS !== "function") {
    throw new Error("WebSocket implementation unavailable");
  }
  const { app, url } = options;
  const defaultModuleName = options.defaultModuleName || "main";
  const commitImmediately = options.commitImmediately === true;
  const reconnectMs = options.reconnectMs ?? 1500;

  let ws = null;
  let closed = false;
  let reconnectTimer = null;
  let pendingCommit = false;

  function applyMessage(rawData) {
    const parsed = parseHotReloadPayload(rawData, defaultModuleName);
    if (!parsed) return;
    if (parsed.kind === "tbc") {
      const status = app.hotReloadTbc(parsed.moduleName, parsed.bytes);
      pendingCommit = true;
      if (commitImmediately && typeof app.commitPendingHotReload === "function") {
        app.commitPendingHotReload();
        pendingCommit = false;
      }
      options.onReload?.({ kind: "tbc", moduleName: parsed.moduleName, status });
    } else if (parsed.kind === "tpak") {
      const res = app.mountTpak(parsed.bytes);
      pendingCommit = true;
      if (commitImmediately && typeof app.commitPendingHotReload === "function") {
        app.commitPendingHotReload();
        pendingCommit = false;
      }
      options.onReload?.({ kind: "tpak", status: res.status, epoch: res.epoch });
    } else if (parsed.kind === "html" && typeof app.loadHtml === "function") {
      const status = app.loadHtml(parsed.html);
      options.onReload?.({ kind: "html", status });
    }
  }

  function connect() {
    if (closed) return;
    ws = new WS(url);
    ws.binaryType = "arraybuffer";
    ws.onopen = () => {
      options.onOpen?.();
    };
    ws.onmessage = (evt) => {
      try {
        applyMessage(evt.data);
      } catch (err) {
        options.onError?.(err);
      }
    };
    ws.onerror = (err) => {
      options.onError?.(err);
    };
    ws.onclose = () => {
      options.onClose?.();
      if (!closed && reconnectMs > 0) {
        reconnectTimer = setTimeout(connect, reconnectMs);
      }
    };
  }

  connect();

  return {
    get hasPendingCommit() {
      return pendingCommit;
    },
    /** Invoke at frame end to commit any staged hot-reload batch quiescently. */
    flushFrameEndCommit() {
      if (!pendingCommit) return 0;
      pendingCommit = false;
      return typeof app.commitPendingHotReload === "function" ? app.commitPendingHotReload() : 0;
    },
    close() {
      closed = true;
      if (reconnectTimer !== null) {
        clearTimeout(reconnectTimer);
        reconnectTimer = null;
      }
      if (ws) {
        try { ws.close(); } catch {}
        ws = null;
      }
    },
  };
}
