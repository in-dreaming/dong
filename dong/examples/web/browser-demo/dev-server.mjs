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
  if (rel !== "" && (rel.startsWith("..") || path.isAbsolute(rel))) {
    return null;
  }
  try {
    const realRoot = fs.existsSync(root) ? fs.realpathSync(root) : root;
    const isWithinRoot = (targetPath) => {
      const r = path.relative(realRoot, targetPath);
      return r === "" || (!r.startsWith("..") && !path.isAbsolute(r));
    };
    if (rel === "") {
      return isWithinRoot(realRoot) ? realRoot : null;
    }
    const parts = rel.split(path.sep).filter(Boolean);
    let current = root;
    for (let i = 0; i < parts.length; i += 1) {
      current = path.join(current, parts[i]);
      let st;
      try {
        st = fs.lstatSync(current);
      } catch (err) {
        if (err && (err.code === "ENOENT" || err.code === "ENOTDIR")) {
          return path.join(current, ...parts.slice(i + 1));
        }
        return null;
      }
      let realCur;
      try {
        realCur = fs.realpathSync(current);
      } catch {
        return null;
      }
      if (!isWithinRoot(realCur)) {
        return null;
      }
      current = realCur;
    }
    return current;
  } catch {
    return null;
  }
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

function resolveRequestTarget(urlPath) {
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
    const fp = resolveContainedPath(__dirname, "index.html");
    return fp ? { root: __dirname, filePath: fp } : null;
  }
  if (clean.startsWith("/dist/")) {
    const root = path.join(DONG_ROOT, "zig-out/web");
    const fp = resolveContainedPath(root, clean.slice("/dist/".length));
    return fp ? { root, filePath: fp } : null;
  }
  if (clean.startsWith("/packages/")) {
    const root = path.join(DONG_ROOT, "packages");
    const fp = resolveContainedPath(root, clean.slice("/packages/".length));
    return fp ? { root, filePath: fp } : null;
  }
  if (clean.startsWith("/examples/")) {
    const root = path.join(DONG_ROOT, "examples");
    const fp = resolveContainedPath(root, clean.slice("/examples/".length));
    return fp ? { root, filePath: fp } : null;
  }
  const fp = resolveContainedPath(__dirname, clean.replace(/^\/+/, ""));
  return fp ? { root: __dirname, filePath: fp } : null;
}

/** Parses incoming RFC 6455 client frames (enforces client masking, control FIN/size, Ping->Pong, Close). */
function attachWsFrameHandler(socket, clients) {
  let buf = Buffer.alloc(0);
  const failProtocol = () => {
    if (!socket.destroyed) socket.end(encodeWsFrame(0x8, Buffer.from([0x03, 0xea]))); // 1002 Protocol Error
    clients.delete(socket);
  };
  socket.on("data", (chunk) => {
    buf = Buffer.concat([buf, chunk]);
    while (buf.length >= 2) {
      const fin = (buf[0] & 0x80) !== 0;
      const rsv = buf[0] & 0x70;
      const opcode = buf[0] & 0x0f;
      const masked = (buf[1] & 0x80) !== 0;
      const rawLen = buf[1] & 0x7f;
      const isControl = opcode >= 0x8;
      // RFC 6455 §5.1 & §5.5: client frames must be masked, RSV must be 0, control frames must be FIN & <=125B.
      if (!masked || rsv !== 0 || (isControl && (!fin || rawLen > 125))) {
        failProtocol();
        return;
      }
      let payloadLen = rawLen;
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
      if (buf.length < offset + 4 + payloadLen) return;
      const mask = buf.subarray(offset, offset + 4);
      const payload = Buffer.from(buf.subarray(offset + 4, offset + 4 + payloadLen));
      for (let i = 0; i < payload.length; i += 1) payload[i] ^= mask[i & 3];
      buf = buf.subarray(offset + 4 + payloadLen);

      if (opcode === 0x8) {
        // RFC 6455 §5.5.1: 1-byte Close payload is invalid -> reply 1002 Protocol Error.
        const closePayload = payload.length === 1
          ? Buffer.from([0x03, 0xea])
          : (payload.length >= 2 ? payload.subarray(0, 2) : Buffer.alloc(0));
        if (!socket.destroyed) socket.end(encodeWsFrame(0x8, closePayload));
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

    const target = resolveRequestTarget(req.url || "/");
    if (!target) {
      res.writeHead(400, { ...commonHeaders, "Content-Type": "text/plain; charset=utf-8" });
      res.end("Bad request");
      return;
    }
    const { root, filePath } = target;

    const acceptEnc = String(req.headers["accept-encoding"] || "");
    const ext = path.extname(filePath).toLowerCase();

    // Serve pre-compressed `.wasm.br` automatically when client supports Brotli!
    if (ext === ".wasm" && acceptEnc.includes("br")) {
      const brPath = resolveContainedPath(root, path.relative(root, filePath + ".br"));
      if (brPath && fs.existsSync(brPath) && fs.statSync(brPath).isFile()) {
        const brBytes = fs.readFileSync(brPath);
        res.writeHead(200, {
          ...commonHeaders,
          "Content-Type": "application/wasm",
          "Content-Encoding": "br",
          "Vary": "Accept-Encoding",
          "Content-Length": brBytes.length,
        });
        res.end(brBytes);
        return;
      }
    }

    let resolved = filePath;
    if (fs.existsSync(resolved) && fs.statSync(resolved).isDirectory()) {
      const idxPath = resolveContainedPath(root, path.relative(root, path.join(resolved, "index.html")));
      if (!idxPath) {
        res.writeHead(400, { ...commonHeaders, "Content-Type": "text/plain; charset=utf-8" });
        res.end("Bad request");
        return;
      }
      resolved = idxPath;
    }
    if (!fs.existsSync(resolved) || !fs.statSync(resolved).isFile()) {
      res.writeHead(404, { ...commonHeaders, "Content-Type": "text/plain; charset=utf-8" });
      res.end("Not found");
      return;
    }

    const bytes = fs.readFileSync(resolved);
    const resolvedExt = path.extname(resolved).toLowerCase();
    const extraHeaders = resolvedExt === ".wasm" ? { "Vary": "Accept-Encoding" } : {};
    res.writeHead(200, {
      ...commonHeaders,
      ...extraHeaders,
      "Content-Type": MIME_TYPES[resolvedExt] || "application/octet-stream",
      "Content-Length": bytes.length,
    });
    res.end(bytes);
  });

  server.on("upgrade", (req, socket) => {
    const urlPath = String(req.url || "").split("?")[0];
    const upgradeHdr = String(req.headers.upgrade || "").toLowerCase();
    const connHdr = String(req.headers.connection || "").toLowerCase();
    const hasUpgradeConn = connHdr.split(",").some((t) => t.trim() === "upgrade");
    const wsVersion = String(req.headers["sec-websocket-version"] || "");
    const key = req.headers["sec-websocket-key"];
    if (
      urlPath !== "/hmr" ||
      upgradeHdr !== "websocket" ||
      !hasUpgradeConn ||
      wsVersion !== "13" ||
      typeof key !== "string" ||
      !key.trim()
    ) {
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
    console.log(`  3D Screens Simple: http://${args.host}:${args.port}/examples/web/3d-screens-simple/`);
    console.log(`  3D HUD Overlay:    http://${args.host}:${args.port}/examples/web/threejs-hud-overlay/`);
    console.log(`  HMR WebSocket:     ws://${args.host}:${args.port}/hmr`);
  });
}
