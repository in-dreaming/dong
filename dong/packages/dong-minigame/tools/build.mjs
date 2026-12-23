// SPDX-License-Identifier: MIT
/**
 * Zero-dependency bundler & minifier for `@dong/minigame`.
 * Reads modular ESM sources from `src-mod/`, bundles into `src/index.mjs`,
 * compacts GLSL shaders, merges declarations, applies safe identifier mangling,
 * and enforces the strict `< 18,500 bytes` (`< 20,000 B`) bundle budget.
 */

import fs from "node:fs";
import path from "node:path";
import zlib from "node:zlib";
import { fileURLToPath } from "node:url";

const PKG_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const SRC_MOD_DIR = path.join(PKG_ROOT, "src-mod");
const OUT_FILE = path.join(PKG_ROOT, "src", "index.mjs");
const HARD_MAX_RAW_BYTES = 35500;
const HARD_MAX_BROTLI_BYTES = 18500;

const MODULE_ORDER = [
  "constants.mjs",
  "transforms.mjs",
  "host-imports.mjs",
  "webgl2-renderer.mjs",
  "canvas2d-renderer.mjs",
  "app.mjs",
];

const PUBLIC_EXPORTS = new Set([
  "DONG_WEB_ABI_VERSION",
  "DONG_DRAWLIST_ABI_VERSION",
  "TSFG_CAPABILITY_DENIED",
  "DONG_KEY",
  "DONG_DRAW_CMD",
  "DONG_DRAW_FLAG",
  "WebCapabilityError",
  "validateStaticWasmPath",
  "detectMinigamePlatform",
  "IDENTITY_MATRIX",
  "multiplyMatrix2d",
  "transformRectAabb",
  "diffCumulativeInput",
  "createMinigameHostImports",
  "createWebGL2Renderer",
  "createCanvas2DRenderer",
  "createDongMinigameApp",
]);

const RESERVED_WORDS = new Set([
  "await", "break", "case", "catch", "class", "const", "continue", "debugger",
  "default", "delete", "do", "else", "enum", "export", "extends", "false",
  "finally", "for", "function", "if", "import", "in", "instanceof", "let",
  "new", "null", "of", "return", "super", "switch", "this", "throw", "true",
  "try", "typeof", "undefined", "var", "void", "while", "with", "yield",
  "async", "from", "as", "static", "get", "set", "constructor", "arguments",
  "NaN", "Infinity", "eval",
]);

const EXPORT_ALIASES = [
  ["DONG_DRAWLIST_ABI_VERSION", "_DA"],
  ["DONG_WEB_ABI_VERSION", "_WA"],
  ["TSFG_CAPABILITY_DENIED", "_CD"],
  ["WebCapabilityError", "_WC"],
  ["validateStaticWasmPath", "_VP"],
  ["detectMinigamePlatform", "_DP"],
  ["IDENTITY_MATRIX", "_IM"],
  ["multiplyMatrix2d", "_MM"],
  ["transformRectAabb", "_TR"],
  ["diffCumulativeInput", "_DC"],
  ["createMinigameHostImports", "_HI"],
  ["createWebGL2Renderer", "_GL"],
  ["createCanvas2DRenderer", "_C2"],
  ["createDongMinigameApp", "_AP"],
];

const KEEP_GLOBALS = new Set([
  ...PUBLIC_EXPORTS,
  ...EXPORT_ALIASES.map(([, a]) => a),
  ...RESERVED_WORDS,
  "Array", "BigInt", "Boolean", "DataView", "Date", "Error", "Float32Array",
  "Function", "JSON", "Map", "Math", "Number", "Object", "Promise", "RangeError",
  "RegExp", "Set", "String", "Symbol", "TextDecoder", "TextEncoder", "Uint32Array",
  "Uint8Array", "WebAssembly", "console", "decodeURIComponent", "escape",
  "globalThis", "isFinite", "parseInt", "setTimeout", "unescape",
]);

function stripModuleSyntax(code) {
  let out = code.replace(/^\s*\/\/\s*SPDX-License-Identifier:[^\n]*\n?/, "");
  out = out.replace(/^\s*import\s+[\s\S]*?from\s+["'][^"']+["'];?\s*/gm, "");
  out = out.replace(/^\s*export\s+(?=(?:async\s+)?function\b|class\b|const\b|let\b|var\b)/gm, "");
  return out;
}

function minifyGlsl(src) {
  return src
    .replace(/\r/g, "")
    .split("\n")
    .map((line) => line.trim())
    .filter(Boolean)
    .map((line) => {
      if (line.startsWith("#")) return line + "\n";
      return line
        .replace(/\s*([=+\-*/<>!&|,;:(){}\[\]?])\s*/g, "$1")
        .replace(/\b0+\.(\d+)/g, ".$1")
        .replace(/(\d+)\.0(?![0-9])/g, "$1.")
        .replace(/\b(return|in|out|uniform|precision|highp|float|int|vec2|vec4|void|for|if|else)\s+/g, "$1 ");
    })
    .join("")
    .replace(/;}/g, "}");
}

const isIdentStart = (ch) => /[A-Za-z_$]/.test(ch);
const isIdentPart = (ch) => /[A-Za-z0-9_$]/.test(ch);
const isDigit = (ch) => ch >= "0" && ch <= "9";

function regexAllowedAfter(prev) {
  if (!prev) return true;
  if (prev.type === "punct") return !/[)\]}]|\+\+|--/.test(prev.value);
  if (prev.type === "word") {
    return /^(return|throw|case|in|of|typeof|void|delete|new|else|do|yield|await|instanceof)$/.test(prev.value);
  }
  return false;
}

function tokenizeJs(src) {
  const tokens = [];
  let i = 0;
  const len = src.length;
  let lastSig = null;
  let sawNl = false;

  const push = (type, value, nlBefore = false) => {
    const tok = { type, value, nlBefore };
    tokens.push(tok);
    lastSig = tok;
  };

  while (i < len) {
    const ch = src[i];
    if (ch === "\n" || ch === "\r") { sawNl = true; i += 1; continue; }
    if (ch === " " || ch === "\t") { i += 1; continue; }
    if (ch === "/" && src[i + 1] === "/") { while (i < len && src[i] !== "\n") i += 1; continue; }
    if (ch === "/" && src[i + 1] === "*") { i += 2; while (i < len && !(src[i] === "*" && src[i + 1] === "/")) i += 1; i += 2; continue; }
    if (ch === '"' || ch === "'") {
      const q = ch;
      let s = ch;
      i += 1;
      while (i < len) {
        const c = src[i++];
        s += c;
        if (c === "\\" && i < len) s += src[i++];
        else if (c === q) break;
      }
      push("str", s, sawNl);
      sawNl = false;
      continue;
    }
    if (ch === "`") {
      const parts = [];
      let chunk = "";
      let hasExpr = false;
      i += 1;
      while (i < len) {
        const c = src[i++];
        if (c === "\\" && i < len) chunk += c + src[i++];
        else if (c === "$" && src[i] === "{") {
          hasExpr = true;
          i += 1;
          parts.push({ type: "tpl_text", value: chunk });
          chunk = "";
          let expr = "";
          let depth = 1;
          while (i < len && depth > 0) {
            const ec = src[i++];
            if (ec === "'" || ec === '"') {
              expr += ec;
              while (i < len) {
                const sc = src[i++];
                expr += sc;
                if (sc === "\\" && i < len) expr += src[i++];
                else if (sc === ec) break;
              }
            } else if (ec === "{") { depth += 1; expr += ec; }
            else if (ec === "}") { depth -= 1; if (depth > 0) expr += ec; }
            else expr += ec;
          }
          parts.push({ type: "tpl_expr", tokens: tokenizeJs(expr) });
        } else if (c === "`") break;
        else chunk += c;
      }
      if (!hasExpr && chunk.startsWith("#version")) chunk = minifyGlsl(chunk);
      parts.push({ type: "tpl_text", value: chunk });
      push("tpl", parts, sawNl);
      sawNl = false;
      continue;
    }
    if (ch === "/" && regexAllowedAfter(lastSig)) {
      let r = "/";
      i += 1;
      let inClass = false;
      while (i < len) {
        const c = src[i++];
        r += c;
        if (c === "\\" && i < len) r += src[i++];
        else if (c === "[") inClass = true;
        else if (c === "]") inClass = false;
        else if (c === "/" && !inClass) break;
      }
      while (i < len && /[a-z]/i.test(src[i])) r += src[i++];
      push("regex", r, sawNl);
      sawNl = false;
      continue;
    }
    if (isDigit(ch) || (ch === "." && isDigit(src[i + 1] || ""))) {
      let num = "";
      while (i < len && /[0-9A-Fa-fxXobn._eE+-]/.test(src[i])) {
        if ((src[i] === "+" || src[i] === "-") && !/[eE]/.test(num[num.length - 1] || "")) break;
        num += src[i++];
      }
      if (/^0\.\d+$/.test(num)) num = num.slice(1);
      else if (num === "1000000") num = "1e6";
      else if (num === "1000") num = "1e3";
      push("num", num, sawNl);
      sawNl = false;
      continue;
    }
    if (isIdentStart(ch)) {
      let id = "";
      while (i < len && isIdentPart(src[i])) id += src[i++];
      push("word", id, sawNl);
      sawNl = false;
      continue;
    }
    const three = src.slice(i, i + 3);
    if (["===", "!==", ">>>", "<<=", ">>=", "**=", "&&=", "||=", "??=", "..."].includes(three)) {
      push("punct", three, sawNl);
      i += 3;
      sawNl = false;
      continue;
    }
    const two = src.slice(i, i + 2);
    if (["==", "!=", "<=", ">=", "&&", "||", "??", "=>", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", "**", "?."].includes(two)) {
      push("punct", two, sawNl);
      i += 2;
      sawNl = false;
      continue;
    }
    push("punct", ch, sawNl);
    i += 1;
    sawNl = false;
  }
  return tokens;
}

function applyGlobalAliases(tokens) {
  const aliases = [
    [["Math", ".", "max"], "_mx", "Math.max"],
    [["Math", ".", "min"], "_mn", "Math.min"],
    [["Math", ".", "ceil"], "_cl", "Math.ceil"],
    [["Math", ".", "round"], "_rn", "Math.round"],
    [["Math", ".", "abs"], "_ab", "Math.abs"],
    [["Math", ".", "floor"], "_fl", "Math.floor"],
    [["Math", ".", "trunc"], "_tr", "Math.trunc"],
    [["Math", ".", "sin"], "_sn", "Math.sin"],
    [["Math", ".", "cos"], "_cs", "Math.cos"],
    [["Object", ".", "freeze"], "_fr", "Object.freeze"],
    [["Array", ".", "from"], "_af", "Array.from"],
    [["Number", ".", "isFinite"], "_nf", "Number.isFinite"],
    [["Math"], "_M", "Math"],
    [["BigInt"], "_BI", "BigInt"],
    [["String"], "_S", "String"],
    [["Uint8Array"], "_U8", "Uint8Array"],
    [["Uint32Array"], "_U3", "Uint32Array"],
    [["Float32Array"], "_F3", "Float32Array"],
    [["DataView"], "_DV", "DataView"],
    [["Map"], "_MP", "Map"],
    [["Set"], "_ST", "Set"],
    [["Promise"], "_PR", "Promise"],
    [["Number"], "_NB", "Number"],
    [["globalThis"], "_GT", "globalThis"],
  ];
  const counts = new Map();
  const scan = (list) => {
    for (let i = 0; i < list.length; i += 1) {
      const tok = list[i];
      if (tok.type === "tpl") {
        for (const p of tok.value) if (p.type === "tpl_expr") scan(p.tokens);
        continue;
      }
      const prev = list[i - 1];
      if (prev && (prev.value === "." || prev.value === "?.")) continue;
      for (const [pat, name] of aliases) {
        if (pat.length === 3 && tok.type === "word" && tok.value === pat[0] &&
            list[i + 1]?.value === "." && list[i + 2]?.type === "word" && list[i + 2]?.value === pat[2]) {
          counts.set(name, (counts.get(name) || 0) + 1);
          i += 2;
          break;
        }
        if (pat.length === 1 && tok.type === "word" && tok.value === pat[0]) {
          if (list[i + 1]?.value === ":" && prev && (prev.value === "{" || prev.value === ",")) break;
          counts.set(name, (counts.get(name) || 0) + 1);
          break;
        }
      }
    }
  };
  scan(tokens);
  const active = aliases.filter(([, name, expr]) => (counts.get(name) || 0) * (expr.length - 1) > expr.length + 3);
  if (!active.length) return { prefixTokens: [], tokens };

  const map3 = new Map(active.filter(([p]) => p.length === 3).map(([p, name]) => [`${p[0]}.${p[2]}`, name]));
  const map1 = new Map(active.filter(([p]) => p.length === 1).map(([p, name]) => [p[0], name]));
  const rewrite = (list) => {
    const out = [];
    for (let i = 0; i < list.length; i += 1) {
      const tok = list[i];
      if (tok.type === "tpl") {
        tok.value = tok.value.map((p) => (p.type === "tpl_expr" ? { ...p, tokens: rewrite(p.tokens) } : p));
        out.push(tok);
        continue;
      }
      const prev = list[i - 1];
      if (!(prev && (prev.value === "." || prev.value === "?.")) && tok.type === "word") {
        if (list[i + 1]?.value === "." && list[i + 2]?.type === "word") {
          const k = `${tok.value}.${list[i + 2].value}`;
          if (map3.has(k)) { out.push({ type: "word", value: map3.get(k), nlBefore: tok.nlBefore }); i += 2; continue; }
        }
        if (map1.has(tok.value) && !(list[i + 1]?.value === ":" && prev && (prev.value === "{" || prev.value === ","))) {
          out.push({ type: "word", value: map1.get(tok.value), nlBefore: tok.nlBefore });
          continue;
        }
      }
      out.push(tok);
    }
    return out;
  };
  const rewritten = rewrite(tokens);
  const prefixTokens = tokenizeJs(`const ${active.map(([, n, e]) => `${n}=${e}`).join(",")};`);
  return { prefixTokens, tokens: rewritten };
}

function mergeConsecutiveDecls(tokens) {
  // Merge consecutive `let a=...; let b=...;` even when initializers contain `{ ... }` arrow bodies.
  const out = [];
  const stack = []; // per-brace-depth: whether previous statement at this depth was a `let` decl
  let canMerge = false;
  let inLetStmt = false;
  let paren = 0;
  let bracket = 0;
  let i = 0;
  while (i < tokens.length) {
    const tok = tokens[i];
    if (tok.type === "tpl") {
      for (const p of tok.value) if (p.type === "tpl_expr") p.tokens = mergeConsecutiveDecls(p.tokens);
      out.push(tok);
      i += 1;
      continue;
    }
    if (tok.value === "(") paren += 1;
    else if (tok.value === ")") paren -= 1;
    else if (tok.value === "[") bracket += 1;
    else if (tok.value === "]") bracket -= 1;
    else if (tok.value === "{") {
      stack.push({ inLetStmt, canMerge, paren, bracket });
      inLetStmt = false;
      canMerge = false;
      paren = 0;
      bracket = 0;
      out.push(tok);
      i += 1;
      continue;
    } else if (tok.value === "}") {
      const saved = stack.pop();
      if (saved) {
        inLetStmt = saved.inLetStmt;
        canMerge = saved.canMerge;
        paren = saved.paren;
        bracket = saved.bracket;
      } else {
        inLetStmt = false;
        canMerge = false;
      }
      out.push(tok);
      i += 1;
      continue;
    }

    if (paren === 0 && bracket === 0 && tok.type === "word" && (tok.value === "class" || tok.value === "function" || tok.value === "async" || tok.value === "return" || tok.value === "if" || tok.value === "for" || tok.value === "while" || tok.value === "try" || tok.value === "else")) {
      const prev = tokens[i - 1];
      if (!prev || prev.value === ";" || prev.value === "{" || prev.value === "}" || tok.nlBefore) {
        inLetStmt = false;
        canMerge = false;
      }
    }

    if (paren === 0 && bracket === 0 && tok.type === "punct" && tok.value === ";") {
      const next = tokens[i + 1];
      if (inLetStmt && next && next.type === "word" && next.value === "let") {
        out.push({ type: "punct", value: ",", nlBefore: false });
        i += 2;
        continue;
      }
      canMerge = inLetStmt;
      inLetStmt = false;
      out.push(tok);
      i += 1;
      continue;
    }

    if (paren === 0 && bracket === 0 && tok.type === "word" && tok.value === "let") {
      const prev = tokens[i - 1];
      const atStmtStart = !prev || prev.value === ";" || prev.value === "{" || prev.value === "}" || tok.nlBefore;
      if (atStmtStart && canMerge) {
        out.push({ type: "punct", value: ",", nlBefore: false });
        inLetStmt = true;
        canMerge = false;
        i += 1;
        continue;
      }
      if (atStmtStart && !(prev && (prev.value === "for"))) {
        inLetStmt = true;
        canMerge = false;
      }
    }
    out.push(tok);
    i += 1;
  }
  return out;
}

function applyExportAliases(tokens) {
  const map = new Map(EXPORT_ALIASES);
  const rewrite = (list) => {
    for (let i = 0; i < list.length; i += 1) {
      const tok = list[i];
      const prev = list[i - 1];
      if (tok.type === "tpl") {
        for (const p of tok.value) if (p.type === "tpl_expr") rewrite(p.tokens);
        continue;
      }
      if (tok.type === "word" && map.has(tok.value) && !(prev && (prev.value === "." || prev.value === "?."))) {
        tok.value = map.get(tok.value);
      }
    }
  };
  // Rewrite body tokens; append export list separately afterwards.
  rewrite(tokens);
  const spec = Array.from(PUBLIC_EXPORTS).map((name) => (map.has(name) ? `${map.get(name)} as ${name}` : name));
  return tokenizeJs(`export{${spec.join(",")}};`);
}

function stripSingleBracesAndSemicolons(code) {
  return code.replace(/;}/g, "}").replace(/,\}/g, "}").replace(/,\]/g, "]");
}

function normalizeConstToLet(tokens) {
  for (const tok of tokens) {
    if (tok.type === "tpl") {
      for (const p of tok.value) if (p.type === "tpl_expr") normalizeConstToLet(p.tokens);
    } else if (tok.type === "word" && tok.value === "const") {
      tok.value = "let";
    }
  }
  return tokens;
}

function collapseRedundantSyntax(tokens) {
  // Strip trailing commas before `}` or `]` and redundant `;` before `}` or `;`.
  const out = [];
  for (let i = 0; i < tokens.length; i += 1) {
    const t = tokens[i];
    const n = tokens[i + 1];
    if (t.type === "tpl") {
      for (const p of t.value) if (p.type === "tpl_expr") p.tokens = collapseRedundantSyntax(p.tokens);
      out.push(t);
      continue;
    }
    if (t.type === "punct" && t.value === "," && n && (n.value === "}" || n.value === "]")) continue;
    if (t.type === "punct" && t.value === ";" && n && (n.value === "}" || n.value === ";")) continue;
    out.push(t);
  }
  return out;
}

function collectSafeRenames(tokens) {
  const declared = new Set();
  const blocked = new Set(KEEP_GLOBALS);
  const counts = new Map();
  const scan = (list) => {
    const stack = [];
    for (let i = 0; i < list.length; i += 1) {
      const tok = list[i];
      const prev = list[i - 1];
      const next = list[i + 1];
      if (tok.type === "tpl") {
        for (const p of tok.value) if (p.type === "tpl_expr") scan(p.tokens);
        continue;
      }
      if (tok.type === "punct") {
        if (tok.value === "{") {
          const isObj = !prev || /([=([{,:;!?&|]|=>|return|throw)$/.test(prev.value);
          stack.push(isObj ? "obj" : "blk");
        } else if (tok.value === "[") stack.push("arr");
        else if (tok.value === "(") stack.push("par");
        else if (tok.value === "}" || tok.value === "]" || tok.value === ")") stack.pop();
        continue;
      }
      if (tok.type !== "word") continue;
      const id = tok.value;
      const top = stack[stack.length - 1];
      counts.set(id, (counts.get(id) || 0) + 1);
      if (prev && (prev.value === "." || prev.value === "?.")) blocked.add(id);
      if (top === "obj" && next && next.value === ":" && prev && (prev.value === "{" || prev.value === ",")) {
        blocked.add(id);
      }
      if (top === "obj" && prev && (prev.value === "{" || prev.value === ",") && next && (next.value === "}" || next.value === ",") && id !== "true" && id !== "false") {
        blocked.add(id);
      }
      if (prev && (prev.value === "const" || prev.value === "let" || prev.value === "var" || prev.value === "function" || prev.value === "class")) {
        declared.add(id);
      }
      if (prev && prev.value === "," && next && next.value === "=" && top !== "obj") {
        declared.add(id);
      }
      if (id.length >= 2 && top === "par" && prev && (prev.value === "(" || prev.value === ",") && next && (next.value === "," || next.value === ")" || next.value === "=")) {
        let d = 1;
        let k = i + 1;
        while (k < list.length && d > 0) {
          if (list[k].value === "(") d += 1;
          else if (list[k].value === ")") d -= 1;
          k += 1;
        }
        if (list[k]?.value === "=>" || list[k]?.value === "{") declared.add(id);
      }
    }
  };
  scan(tokens);
  const toRename = Array.from(declared)
    .filter((id) => !blocked.has(id) && id.length >= 2)
    .sort((a, b) => (counts.get(b) * b.length) - (counts.get(a) * a.length));

  const used = new Set([...blocked, ...counts.keys()]);
  const FIRST = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_$";
  const REST = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_$";
  let idx = 0;
  const nextName = () => {
    for (;;) {
      let n = idx++;
      let s;
      if (n < FIRST.length) s = FIRST[n];
      else {
        s = FIRST[n % FIRST.length];
        let r = Math.floor(n / FIRST.length) - 1;
        while (r >= 0) { s += REST[r % REST.length]; r = Math.floor(r / REST.length) - 1; }
      }
      if (!used.has(s) && !RESERVED_WORDS.has(s)) { used.add(s); return s; }
    }
  };

  const map = new Map();
  for (const id of toRename) {
    const s = nextName();
    if (s.length < id.length) map.set(id, s);
  }
  const apply = (list) => {
    for (const tok of list) {
      if (tok.type === "tpl") {
        for (const p of tok.value) if (p.type === "tpl_expr") apply(p.tokens);
      } else if (tok.type === "word" && map.has(tok.value)) {
        tok.value = map.get(tok.value);
      }
    }
  };
  apply(tokens);
  return map.size;
}

function needsSep(prev, cur) {
  if (!prev) return false;
  const p = prev.value;
  const c = cur.value;
  const pw = prev.type === "word" || prev.type === "num" || prev.type === "regex";
  const cw = cur.type === "word" || cur.type === "num" || cur.type === "regex";
  if (pw && cw) return true;
  if ((p === "+" || p === "++") && (c === "+" || c === "++")) return true;
  if ((p === "-" || p === "--") && (c === "-" || c === "--")) return true;
  if (p === "/" && (c === "/" || c === "*")) return true;
  return false;
}

function emitMinified(tokens) {
  const out = [];
  let prev = null;
  const headerParens = [];
  for (let i = 0; i < tokens.length; i += 1) {
    const tok = tokens[i];
    if (tok.type === "punct" && tok.value === ";" && tokens[i + 1]?.type === "punct" && tokens[i + 1]?.value === "}") continue;
    let val = tok.value;
    if (tok.type === "tpl") {
      val = "`" + tok.value.map((p) => (p.type === "tpl_text" ? p.value : "${" + emitMinified(p.tokens) + "}")).join("") + "`";
    } else if (tok.type === "word" && prev?.value !== ".") {
      if (val === "true") val = "!0";
      else if (val === "false") val = "!1";
      else if (val === "undefined") val = "void 0";
    }
    const next = { type: tok.type, value: val };
    const closingHeader = val === ")" && headerParens.length > 0 && headerParens[headerParens.length - 1] === 1;
    if (prev && tok.nlBefore) {
      const prevWasHeaderClose = prev.isHeaderClose === true;
      const prevEnd =
        !prevWasHeaderClose &&
        (prev.type === "word" || prev.type === "num" || prev.type === "str" ||
        prev.type === "tpl" || prev.type === "regex" ||
        prev.value === ")" || prev.value === "]" || prev.value === "}" ||
        prev.value === "++" || prev.value === "--");
      const curStart =
        tok.type === "word" || tok.type === "str" || tok.type === "tpl" ||
        tok.type === "num" || tok.type === "regex" ||
        val === "[" || val === "(" || val === "`" || val === "+" || val === "-" || val === "!";
      const kwCont =
        prev.type === "word" &&
        /^(return|throw|case|in|of|typeof|void|delete|new|else|do|const|let|var|if|for|while|switch|catch|finally|function|async|class|extends|await|yield)$/.test(prev.value);
      const curCont =
        val === "." || val === "?." || val === "?" || val === ":" || val === "," ||
        val === ";" || val === "else" || val === "catch" || val === "finally";
      if (prevEnd && curStart && !kwCont && !curCont) {
        out.push(";");
        prev = { type: "punct", value: ";" };
      } else if (needsSep(prev, next)) out.push(" ");
    } else if (needsSep(prev, next)) out.push(" ");
    if (val === "(") {
      if (prev?.type === "word" && /^(if|for|while|with)$/.test(prev.value)) headerParens.push(1);
      else if (headerParens.length > 0) headerParens[headerParens.length - 1] += 1;
    } else if (val === ")" && headerParens.length > 0) {
      if (closingHeader) {
        headerParens.pop();
        next.isHeaderClose = true;
      } else {
        headerParens[headerParens.length - 1] -= 1;
      }
    }
    out.push(val);
    prev = next;
  }
  return out.join("").replace(/;}/g, "}");
}

function hoistRepeatedProps(tokens) {
  // Pure-JS, zero-eval optimization: hoist repeated `.prop` accesses (and repeated string literals)
  // into short top-level constants strictly when net raw-byte savings > 0.
  const skipProps = new Set(["prototype", "constructor", "default", "then", "catch", "finally"]);
  const propCounts = new Map();
  const strCounts = new Map();
  const usedIds = new Set([...KEEP_GLOBALS]);
  const scan = (list) => {
    for (let i = 0; i < list.length; i += 1) {
      const t = list[i];
      if (t.type === "tpl") {
        for (const p of t.value) if (p.type === "tpl_expr") scan(p.tokens);
        continue;
      }
      if (t.type === "word") usedIds.add(t.value);
      if (t.type === "str" && t.value.length >= 6) {
        strCounts.set(t.value, (strCounts.get(t.value) || 0) + 1);
      }
      if (t.type === "punct" && (t.value === "." || t.value === "?.")) {
        const next = list[i + 1];
        const next2 = list[i + 2];
        if (next && next.type === "word" && next.value.length >= 5 && !skipProps.has(next.value)) {
          if (list[i - 2]?.value === "new" && next2?.value === "(") continue;
          propCounts.set(next.value, (propCounts.get(next.value) || 0) + 1);
        }
      }
    }
  };
  scan(tokens);
  const chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  const pool = [];
  for (const pre of ["_", "$"]) {
    for (const c of chars) {
      const name = pre + c;
      if (!usedIds.has(name) && !RESERVED_WORDS.has(name)) pool.push(name);
    }
  }
  const cands = [];
  for (const [prop, count] of propCounts) {
    const net = count * (prop.length - 3) - (prop.length + 6);
    if (net > 0) cands.push({ kind: "prop", key: prop, lit: JSON.stringify(prop), net });
  }
  for (const [str, count] of strCounts) {
    // Only hoist if no property shares same literal (deduped below).
    const net = count * (str.length - 2) - (str.length + 4);
    if (net > 0) cands.push({ kind: "str", key: str, lit: str, net });
  }
  cands.sort((a, b) => b.net - a.net);
  const chosen = [];
  const propMap = new Map();
  const strMap = new Map();
  let pIdx = 0;
  for (const c of cands) {
    if (pIdx >= pool.length) break;
    if (c.kind === "prop") {
      const k = pool[pIdx++];
      propMap.set(c.key, k);
      chosen.push([k, c.lit]);
    } else if (!strMap.has(c.key)) {
      const k = pool[pIdx++];
      strMap.set(c.key, k);
      chosen.push([k, c.lit]);
    }
  }
  if (chosen.length === 0) return { prefixTokens: [], tokens };

  const rewrite = (list) => {
    const out = [];
    for (let i = 0; i < list.length; i += 1) {
      const t = list[i];
      if (t.type === "tpl") {
        t.value = t.value.map((p) => (p.type === "tpl_expr" ? { ...p, tokens: rewrite(p.tokens) } : p));
        out.push(t);
        continue;
      }
      const next = list[i + 1];
      if (t.type === "punct" && (t.value === "." || t.value === "?.") && next && next.type === "word" && propMap.has(next.value) && !(list[i - 2]?.value === "new" && list[i + 2]?.value === "(")) {
        if (t.value === "?.") out.push({ type: "punct", value: "?.", nlBefore: false });
        out.push({ type: "punct", value: "[", nlBefore: false });
        out.push({ type: "word", value: propMap.get(next.value), nlBefore: false });
        out.push({ type: "punct", value: "]", nlBefore: false });
        i += 1;
        continue;
      }
      if (t.type === "str" && strMap.has(t.value)) {
        out.push({ type: "word", value: strMap.get(t.value), nlBefore: t.nlBefore });
        continue;
      }
      out.push(t);
    }
    return out;
  };
  const rewritten = rewrite(tokens);
  const prefixTokens = tokenizeJs(`let ${chosen.map(([k, v]) => `${k}=${v}`).join(",")};`);
  return { prefixTokens, tokens: rewritten };
}

function build() {
  const parts = MODULE_ORDER.map((m) => stripModuleSyntax(fs.readFileSync(path.join(SRC_MOD_DIR, m), "utf8")));
  let tokens = tokenizeJs(parts.join("\n"));
  const exportTokens = applyExportAliases(tokens);
  const { prefixTokens, tokens: aliased } = applyGlobalAliases(tokens);
  tokens = prefixTokens.length ? [...prefixTokens, ...aliased] : aliased;
  tokens = normalizeConstToLet(tokens);
  tokens = collapseRedundantSyntax(tokens);
  tokens = mergeConsecutiveDecls(tokens);
  tokens = collapseRedundantSyntax(tokens);
  const renamed = collectSafeRenames(tokens);
  const { prefixTokens: propPrefix, tokens: propTokens } = hoistRepeatedProps(tokens);
  tokens = propPrefix.length ? [...propPrefix, ...propTokens] : propTokens;
  tokens = [...tokens, { type: "punct", value: ";", nlBefore: false }, ...exportTokens];
  const output = `// SPDX-License-Identifier: MIT\n${stripSingleBracesAndSemicolons(emitMinified(tokens))}\n`;
  fs.mkdirSync(path.dirname(OUT_FILE), { recursive: true });
  fs.writeFileSync(OUT_FILE, output, "utf8");
  const rawBytes = Buffer.byteLength(output, "utf8");
  const brotliBytes = zlib.brotliCompressSync(Buffer.from(output, "utf8")).length;
  console.log(
    `Built @dong/minigame bundle: ${OUT_FILE} (raw=${rawBytes} / max ${HARD_MAX_RAW_BYTES} B, brotli=${brotliBytes} / max ${HARD_MAX_BROTLI_BYTES} B, renamed ${renamed} ids)`,
  );
  if (rawBytes >= HARD_MAX_RAW_BYTES) {
    throw new Error(`@dong/minigame raw bundle exceeded budget: ${rawBytes} >= ${HARD_MAX_RAW_BYTES} bytes`);
  }
  if (brotliBytes >= HARD_MAX_BROTLI_BYTES) {
    throw new Error(`@dong/minigame brotli bundle exceeded budget: ${brotliBytes} >= ${HARD_MAX_BROTLI_BYTES} bytes`);
  }
}

build();
