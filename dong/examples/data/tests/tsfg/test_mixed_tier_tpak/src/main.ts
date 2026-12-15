// SPDX-License-Identifier: MIT
// ECP-0013 / ECP-0014 Fixture: Mixed-Tier `@interpreted` AOT<->VM execution,
// 0-ULP pure-software deterministic Math parity, and signed `.tpak` live-patch target.

import {
  Document,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

let gDoc: Document | null = null;
let gMixedCalls: i32 = 0;

function aotScale(v: i32): i32 {
  gMixedCalls = gMixedCalls + 1;
  return v * 3 + 7;
}

@interpreted
export function formatMixedBanner(base: i32, tag: string): string {
  const scaled: i32 = aotScale(base);
  return `${tag}:${scaled}#${gMixedCalls}`;
}

export function computeMixedTierProbe(x: i32): i64 {
  const banner: string = formatMixedBanner(x, "ecp");
  let readbackOk: i64 = 0;
  const doc = gDoc;
  if (doc !== null) {
    const bannerEl = doc.mustById("banner");
    bannerEl.setText(banner);
    hostFlushCmds();
    if (bannerEl.getText() === banner) {
      readbackOk = 1;
    }
  } else {
    readbackOk = 1;
  }
  const lenPart: i64 = toI64(banner.length) * 1000;
  const callPart: i64 = toI64(gMixedCalls) * 100;
  return lenPart + callPart + toI64(x) + readbackOk;
}

export function computeDeterministicMathBits(): i64 {
  const s: f64 = Math.sin(0.75);
  const c: f64 = Math.cos(1.25);
  const a: f64 = Math.atan2(0.6, 0.8);
  const p: f64 = Math.pow(1.5, 2.25);
  const q: f64 = Math.sqrt(2.0);
  const combined: f64 = s + c + a + p + q;

  const b0: u64 = f64ToU64Bits(s);
  const b1: u64 = f64ToU64Bits(c);
  const b2: u64 = f64ToU64Bits(a);
  const b3: u64 = f64ToU64Bits(p);
  const b4: u64 = f64ToU64Bits(q);
  const b5: u64 = f64ToU64Bits(combined);

  const acc: u64 = (b0 ^ b1) ^ (b2 ^ b3) ^ (b4 ^ b5);
  return wrapI64(acc);
}

export function getPatchableBonus(v: i32): i64 {
  return toI64(v) * 10 + 1;
}

export function main(): i32 {
  registerApp((doc: Document): void => {
    gDoc = doc;
    doc.mustById("banner").setText("Initialized");
    doc.mustById("bonus-out").setText(`Bonus(5)=${getPatchableBonus(5)}`);
    doc.mustById("status").setText("Mixed-Tier & TPAK Fixture Ready");
  });
  return 1;
}
