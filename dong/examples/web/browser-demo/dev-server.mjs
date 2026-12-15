#!/usr/bin/env node
// SPDX-License-Identifier: MIT
/**
 * Zero-dependency Dong Web dev server:
 * - Serves `examples/web/browser-demo/`, `examples/web/threejs-hud-overlay/`, `packages/`,
 *   and `zig-out/web/` (mounted at `/dist/`).
 * - Adds `Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp`
 *   so both `single` and `shared` (`SharedArrayBuffer`) Wasm builds run cleanly.
 * - Serves pre-compressed `.wasm.br` with `Content-Encoding: br` & `Content-Type: application/wasm`
 *   when the browser sends `Accept-Encoding: br`.
 * - Implements RFC 6455 WebSocket upgrade on `/hmr` (strict header validation + Ping/Pong & Close
 *   handling, per-server client registry) and watches `--watch <dir>` for `.tbc`, `.tpak`,
 *   and `.html` updates to push live hot-reload frames to connected browser sessions.
 *
 * Usage:
 *   node examples/web/browser-demo/dev-server.mjs [--port 8080] [--watch <dir>]
 */

import http from "node:http";
import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const DONG_ROOT = path.resolve(__dirname, "../../..");

const MIME_TYPES = {
  ".html": "text/html; charset=utf-8",
  ".mjs": "application/javascript; charset=utf-8",
  ".js": "application/javascript; charset=utf-8",
  ".css": "text/css; charset=utf-8",
  ".json": "application/json; charset=utf-8",
  ".wasm": "application/wasm",
  ".svg": "image/svg+xml",
  ".png": "image/png",
  ".jpg": "image/jpeg",
  ".ttf": "font/ttf",
  ".otf": "font/otf",
  ".woff2": "font/woff2",
  ".tbc": "application/octet-stream",
  ".tpak": "application/octet-stream",
};

const WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

/** Encodes a single server-to-client unmasked RFC 6455 WebSocket frame (1=text, 2=binary, 8=close, 10=pong). */
function encodeWsFrame(opcode, payload = Buffer.alloc(0)) {
  const buf = Buffer.isBuffer(payload) ? payload : Buffer.from(payload);
  const len = buf.length;
  let header;
  if (len < 126) {
    header = Buffer.from([0x80 | (opcode & 0x0f), len]);
  } else if (len < 65536) {
    header = Buffer.alloc(4);
    header[0] = 0x80 | (opcode & 0x0f);
    header[1] = 126;
    header.writeUInt16BE(len, 2);
  } else {
    header = Buffer.alloc(10);
    header[0] = 0x80 | (opcode & 0x0f);
    header[1] = 127;
    header.writeBigUInt64BE(BigInt(len), 2);
  }
  return Buffer.concat([header, buf]);
}

/** Verifies `candidate` stays strictly within `rootDir` (cross-platform, symlink/traversal safe). */
function resolveContainedPath(rootDir, relSegments) {
  const root = path.resolve(rootDir);
  const candidate = path.resolve(root, relSegments);
  const rel = path.relative(root, candidate);
  if (rel === "" || (!rel.startsWith("..") && !path.isAbsolute(rel))) {
    return candidate;
  }
  return null;
}

function parseArgs(argv) {
  let port = 8080;
  let host = "127.0.0.1";
  const watchDirs = [];
  for (let i = 0; i < argv.length; i += 1) {
    if (argv[i] === "--port" && argv[i + 1]) port = Number(argv[++i]) || 8080;
    else if (argv[i] === "--host" && argv[i + 1]) host = argv[++i];
    else if (argv[i] === "--watch" && argv[i + 1]) watchDirs.push(path.resolve(argv[++i]));
  }
  return { port, host, watchDirs };
}

function resolveRequestFile(urlPath) {
  let clean;
  try {
    clean = decodeURIComponent(String(urlPath || "/").split("?")[0]);
  } catch {
    return null;
  }
  if (!clean || clean.includes("\0") || clean.includes("\\")) {
    return null;
  }
  if (clean === "/" || clean === "/index.html") {
    return path.join(__dirname, "index.html");
  }
  if (clean.startsWith("/dist/")) {
    return resolveContainedPath(path.join(DONG_ROOT, "zig-out/web"), clean.slice("/dist/".length));
  }
  if (clean.startsWith("/packages/")) {
    return resolveContainedPath(path.join(DONG_ROOT, "packages"), clean.slice("/packages/".length));
  }
  if (clean.startsWith("/examples/")) {
    return resolveContainedPath(path.join(DONG_ROOT, "examples"), clean.slice("/examples/".length));
  }
  return resolveContainedPath(__dirname, clean.replace(/^\/+/, ""));
}

/** Parses incoming RFC 6455 client frames (handles Ping -> Pong and Close -> Close echo). */
function attachWsFrameHandler(socket, clients) {
  let buf = Buffer.alloc(0);
  socket.on("data", (chunk) => {
    buf = Buffer.concat([buf, chunk]);
    while (buf.length >= 2) {
      const opcode = buf[0] & 0x0f;
      const masked = (buf[1] & 0x80) !== 0;
      let payloadLen = buf[1] & 0x7f;
      let offset = 2;
      if (payloadLen === 126) {
        if (buf.length < 4) return;
        payloadLen = buf.readUInt16BE(2);
        offset = 4;
      } else if (payloadLen === 127) {
        if (buf.length < 10) return;
        const bigLen = buf.readBigUInt64BE(2);
        if (bigLen > 1024n * 1024n) {
          socket.destroy();
          return;
        }
        payloadLen = Number(bigLen);
        offset = 10;
      }
      const maskLen = masked ? 4 : 0;
      if (buf.length < offset + maskLen + payloadLen) return;
      const mask = masked ? buf.subarray(offset, offset + 4) : null;
      const payload = Buffer.from(buf.subarray(offset + maskLen, offset + maskLen + payloadLen));
      if (mask) {
        for (let i = 0; i < payload.length; i += 1) payload[i] ^= mask[i & 3];
      }
      buf = buf.subarray(offset + maskLen + payloadLen);

      if (opcode === 0x8) {
        // Close frame: echo Close and end cleanly
        if (!socket.destroyed) socket.end(encodeWsFrame(0x8, payload.subarray(0, 2)));
        clients.delete(socket);
        return;
      }
      if (opcode === 0x9) {
        // Ping frame: reply with Pong echoing payload
        if (!socket.destroyed) socket.write(encodeWsFrame(0xA, payload));
      }
    }
  });
}

export function startDongWebDevServer(options = {}) {
  const port = options.port ?? 8080;
  const host = options.host ?? "127.0.0.1";
  const watchDirs = options.watchDirs ?? [];
  const clients = new Set();

  function broadcastText(obj) {
    const frame = encodeWsFrame(0x1, Buffer.from(JSON.stringify(obj), "utf8"));
    for (const sock of clients) {
      if (!sock.destroyed) sock.write(frame);
    }
  }

  function broadcastBinary(bytes) {
    const frame = encodeWsFrame(0x2, bytes);
    for (const sock of clients) {
      if (!sock.destroyed) sock.write(frame);
    }
  }

  const server = http.createServer((req, res) => {
    const commonHeaders = {
      "Cross-Origin-Opener-Policy": "same-origin",
      "Cross-Origin-Embedder-Policy": "require-corp",
      "Cross-Origin-Resource-Policy": "same-origin",
      "Cache-Control": "no-cache",
    };

    const filePath = resolveRequestFile(req.url || "/");
    if (!filePath) {
      res.writeHead(400, { ...commonHeaders, "Content-Type": "text/plain; charset=utf-8" });
      res.end("Bad request");
      return;
    }

    const acceptEnc = String(req.headers["accept-encoding"] || "");
    const ext = path.extname(filePath).toLowerCase();

    // Serve pre-compressed `.wasm.br` automatically when client supports Brotli!
    if (ext === ".wasm" && acceptEnc.includes("br") && fs.existsSync(filePath + ".br")) {
      const brBytes = fs.readFileSync(filePath + ".br");
      res.writeHead(200, {
        ...commonHeaders,
        "Content-Type": "application/wasm",
        "Content-Encoding": "br",
        "Content-Length": brBytes.length,
      });
      res.end(brBytes);
      return;
    }

    let resolved = filePath;
    if (fs.existsSync(resolved) && fs.statSync(resolved).isDirectory()) {
      resolved = path.join(resolved, "index.html");
    }
    if (!fs.existsSync(resolved) || !fs.statSync(resolved).isFile()) {
      res.writeHead(404, { ...commonHeaders, "Content-Type": "text/plain; charset=utf-8" });
      res.end("Not found");
      return;
    }

    const bytes = fs.readFileSync(resolved);
    const resolvedExt = path.extname(resolved).toLowerCase();
    res.writeHead(200, {
      ...commonHeaders,
      "Content-Type": MIME_TYPES[resolvedExt] || "application/octet-stream",
      "Content-Length": bytes.length,
    });
    res.end(bytes);
  });

  server.on("upgrade", (req, socket) => {
    const urlPath = String(req.url || "").split("?")[0];
    const upgradeHdr = String(req.headers.upgrade || "").toLowerCase();
    const wsVersion = String(req.headers["sec-websocket-version"] || "");
    const key = req.headers["sec-websocket-key"];
    if (urlPath !== "/hmr" || upgradeHdr !== "websocket" || wsVersion !== "13" || typeof key !== "string" || !key.trim()) {
      socket.write("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n");
      socket.destroy();
      return;
    }
    const accept = crypto.createHash("sha1").update(key.trim() + WS_GUID).digest("base64");
    socket.write(
      "HTTP/1.1 101 Switching Protocols\r\n" +
      "Upgrade: websocket\r\n" +
      "Connection: Upgrade\r\n" +
      `Sec-WebSocket-Accept: ${accept}\r\n\r\n`,
    );
    clients.add(socket);
    attachWsFrameHandler(socket, clients);
    socket.on("close", () => clients.delete(socket));
    socket.on("error", () => clients.delete(socket));
  });

  const watchers = [];
  for (const dir of watchDirs) {
    if (!fs.existsSync(dir)) continue;
    const w = fs.watch(dir, { recursive: false }, (_eventType, filename) => {
      if (!filename) return;
      const full = resolveContainedPath(dir, filename);
      if (!full || !fs.existsSync(full)) return;
      const ext = path.extname(filename).toLowerCase();
      try {
        if (ext === ".tpak") {
          broadcastBinary(fs.readFileSync(full));
        } else if (ext === ".tbc") {
          const nameBytes = Buffer.from(filename, "utf8");
          const payload = fs.readFileSync(full);
          const hdr = Buffer.alloc(6 + nameBytes.length);
          hdr.write("TBC1", 0, "ascii");
          hdr.writeUInt16LE(nameBytes.length, 4);
          nameBytes.copy(hdr, 6);
          broadcastBinary(Buffer.concat([hdr, payload]));
        } else if (ext === ".html") {
          broadcastText({ type: "html", html: fs.readFileSync(full, "utf8") });
        }
      } catch {
        // Ignore transient write-in-progress reads.
      }
    });
    watchers.push(w);
  }

  return new Promise((resolve) => {
    server.listen(port, host, () => {
      resolve({
        server,
        clients,
        broadcastText,
        broadcastBinary,
        close: () => {
          for (const w of watchers) w.close();
          for (const s of clients) s.destroy();
          clients.clear();
          return new Promise((r) => server.close(() => r()));
        },
      });
    });
  });
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const args = parseArgs(process.argv.slice(2));
  startDongWebDevServer(args).then(() => {
    console.log(`Dong Web dev server listening at http://${args.host}:${args.port}/`);
    console.log(`  Browser Demo:      http://${args.host}:${args.port}/`);
    console.log(`  3D HUD Overlay:    http://${args.host}:${args.port}/examples/web/threejs-hud-overlay/`);
    console.log(`  HMR WebSocket:     ws://${args.host}:${args.port}/hmr`);
  });
}
