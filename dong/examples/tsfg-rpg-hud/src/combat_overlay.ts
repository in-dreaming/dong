// SPDX-License-Identifier: MIT
// Zero-GC 200+ entity Dynamic Combat Overlay (floating combat numbers, unit healthbars,
// skill cooldown overlays, and live minimap radar) using ScratchByteWriter + ddFlushScratch.

import {
  CMD_OVERLAY_CIRCLE,
  CMD_OVERLAY_CLEAR,
  CMD_OVERLAY_RECT,
  ddFlushScratch,
  ddWriteText,
  ddWriteTextInt,
  packRgba,
} from "@dong/ui";

export const FLOATING_NUM_COUNT: u32 = 208;
export const UNIT_COUNT: u32 = 16;
export const SKILL_COUNT: u32 = 6;
export const RADAR_DOT_COUNT: u32 = 32;

// Hoisted module-level strings (allocated once in $moduleInit so hot loop has 0 GenGc allocs)
const LABEL_BOSS_NAME: string = "ASHEN OVERLORD";
const LABEL_OVERLAY_TAG: string = "0-GC DD";

// Pre-allocated fixed-capacity SoA arrays for 208 active floating combat numbers & hit sparks
let gDmgBaseX: f32[] = [];
let gDmgBaseY: f32[] = [];
let gDmgSpeed: f32[] = [];
let gDmgAmount: i32[] = [];
let gDmgPhaseOffset: u32[] = [];
let gDmgKind: u8[] = []; // 0=normal dmg, 1=crit dmg, 2=heal

// Pre-allocated fixed-capacity SoA arrays for 16 unit healthbars
let gUnitX: f32[] = [];
let gUnitY: f32[] = [];
let gUnitW: f32[] = [];
let gUnitHp: i32[] = [];
let gUnitMaxHp: i32[] = [];
let gUnitHostile: u8[] = [];

// Pre-allocated fixed-capacity arrays for 6 skill cooldown overlays (in frames, 60fps)
let gSkillCdFrames: i32[] = [];
let gSkillMaxCdFrames: i32[] = [];

// Pre-allocated fixed-capacity SoA arrays for 32 minimap radar dots
let gRadarAngle: f32[] = [];
let gRadarSpeed: f32[] = [];
let gRadarRadius: f32[] = [];
let gRadarKind: u8[] = []; // 0=ally, 1=hostile, 2=elite

let gOverlayEnabled: bool = true;
let gRadarEnabled: bool = true;
let gCombatFrameTick: u32 = 0;

export function setOverlayEnabled(enabled: bool): void {
  gOverlayEnabled = enabled;
}

export function isOverlayEnabled(): bool {
  return gOverlayEnabled;
}

export function setRadarEnabled(enabled: bool): void {
  gRadarEnabled = enabled;
}

export function isRadarEnabled(): bool {
  return gRadarEnabled;
}

export function getCombatFrameTick(): u32 {
  return gCombatFrameTick;
}

export function triggerSkillCooldown(slotIdx: u32): void {
  if (slotIdx < SKILL_COUNT) {
    gSkillCdFrames[slotIdx] = gSkillMaxCdFrames[slotIdx];
  }
}

export function triggerCombatBurst(): void {
  for (let i: u32 = 0; i < SKILL_COUNT; i = i + 1) {
    if (i < 3) {
      gSkillCdFrames[i] = gSkillMaxCdFrames[i];
    }
  }
  // Deal burst damage to boss & frontline units
  for (let u: u32 = 0; u < UNIT_COUNT; u = u + 1) {
    if (gUnitHostile[u] !== 0) {
      const nextHp: i32 = gUnitHp[u] - (u === 0 ? 450 : 120);
      gUnitHp[u] = nextHp > 0 ? nextHp : gUnitMaxHp[u];
    }
  }
}

export function triggerCombatHeal(): void {
  for (let u: u32 = 0; u < UNIT_COUNT; u = u + 1) {
    if (gUnitHostile[u] === 0) {
      const nextHp: i32 = gUnitHp[u] + 180;
      gUnitHp[u] = nextHp < gUnitMaxHp[u] ? nextHp : gUnitMaxHp[u];
    }
  }
}

export function initCombatOverlayState(): void {
  gDmgBaseX = [];
  gDmgBaseY = [];
  gDmgSpeed = [];
  gDmgAmount = [];
  gDmgPhaseOffset = [];
  gDmgKind = [];

  // Deterministic LCG seed for 100% VM === AOT parity
  let seed: u32 = 0x51a7c3d9;
  for (let i: u32 = 0; i < FLOATING_NUM_COUNT; i = i + 1) {
    seed = seed * 1664525 + 1013904223;
    const rx: u32 = (seed >> 16) % 216;
    seed = seed * 1664525 + 1013904223;
    const ry: u32 = (seed >> 16) % 300;
    seed = seed * 1664525 + 1013904223;
    const mag: i32 = toI32(25 + ((seed >> 16) % 480));
    const kindMod: u32 = i % 7;
    const kind: u8 = kindMod === 0 ? 1 : (kindMod === 5 ? 2 : 0);

    // Center combat arena interior: x in [306..522], y in [150..450]
    gDmgBaseX.push(306.0 + toF32(rx));
    gDmgBaseY.push(152.0 + toF32(ry));
    gDmgSpeed.push(0.45 + toF32(i % 5) * 0.14);
    gDmgAmount.push(kind === 2 ? mag : (kind === 1 ? -(mag * 2) : -mag));
    gDmgPhaseOffset.push((i * 19) % 64);
    gDmgKind.push(kind);
  }

  // 16 units: unit 0 is Citadel Boss, units 1..10 hostile squad, units 11..15 allies
  gUnitX = [];
  gUnitY = [];
  gUnitW = [];
  gUnitHp = [];
  gUnitMaxHp = [];
  gUnitHostile = [];

  // Unit 0: Boss bar at top of arena
  gUnitX.push(308.0);
  gUnitY.push(110.0);
  gUnitW.push(246.0);
  gUnitHp.push(7420);
  gUnitMaxHp.push(10000);
  gUnitHostile.push(1);

  for (let u: u32 = 1; u < UNIT_COUNT; u = u + 1) {
    const idx: u32 = u - 1;
    const col: u32 = idx % 3;
    const row: u32 = idx / 3;
    const isHostile: u8 = u <= 10 ? 1 : 0;
    gUnitX.push(308.0 + toF32(col) * 84.0);
    gUnitY.push(140.0 + toF32(row) * 70.0);
    gUnitW.push(72.0);
    const maxHp: i32 = isHostile !== 0 ? 1000 : 1200;
    const curHp: i32 = maxHp - toI32(((u * 137) % 520));
    gUnitHp.push(curHp);
    gUnitMaxHp.push(maxHp);
    gUnitHostile.push(isHostile);
  }

  // 6 skills with initial demo cooldown states (slots 1, 2, 4 actively cooling down on frame 0)
  gSkillMaxCdFrames = [180, 300, 420, 240, 360, 600];
  gSkillCdFrames = [0, 145, 290, 0, 195, 0];

  // 32 minimap radar blips
  gRadarAngle = [];
  gRadarSpeed = [];
  gRadarRadius = [];
  gRadarKind = [];
  for (let r: u32 = 0; r < RADAR_DOT_COUNT; r = r + 1) {
    const angle: f32 = toF32(r) * 0.19635;
    const spd: f32 = (r % 2 === 0 ? 1.0 : -1.0) * (0.012 + toF32(r % 6) * 0.005);
    const dist: f32 = 12.0 + toF32((r * 11) % 38);
    const kind: u8 = r % 8 === 0 ? 2 : (r % 3 === 0 ? 0 : 1);
    gRadarAngle.push(angle);
    gRadarSpeed.push(spd);
    gRadarRadius.push(dist);
    gRadarKind.push(kind);
  }
}

/**
 * Pure zero-copy, zero-GC Direct Draw Combat Overlay frame encoder.
 * Simulates all 208 floating combat numbers, 16 unit healthbars, 6 skill cooldown overlays,
 * and 32 live minimap radar dots using ScratchByteWriter -> ddFlushScratch with 0 GenGc allocs.
 */
@no_alloc
@no_gc
export function encodeCombatOverlayFrame(viewId: u32, frameIdx: u32): u32 {
  return withScratch((arena: ScratchArena): u32 => {
    const scratch: ScratchSpan<u8> = arena.allocSpan<u8>(8192);
    const w: ScratchByteWriter = scratchByteWriter(scratch);

    w.writeU8(CMD_OVERLAY_CLEAR);

    if (!gOverlayEnabled) {
      const emptyWritten: u32 = w.offset;
      ddFlushScratch(viewId, scratch, emptyWritten);
      return emptyWritten;
    }

    const tF: f32 = toF32(frameIdx);

    // 1. Boss nameplate + 16 unit healthbars
    const barBgCol: u32 = packRgba(15, 26, 44, 225);
    const bossHpCol: u32 = packRgba(239, 68, 68, 255);
    const enemyHpCol: u32 = packRgba(248, 113, 113, 240);
    const allyHpCol: u32 = packRgba(34, 197, 94, 240);
    const bossLabelCol: u32 = packRgba(254, 202, 202, 255);

    ddWriteText(w, 308.0, 96.0, 10.0, bossLabelCol, LABEL_BOSS_NAME);
    ddWriteText(w, 514.0, 96.0, 9.0, packRgba(56, 189, 248, 220), LABEL_OVERLAY_TAG);

    for (let u: u32 = 0; u < UNIT_COUNT; u = u + 1) {
      const ux: f32 = gUnitX[u];
      const uy: f32 = gUnitY[u];
      const uw: f32 = gUnitW[u];
      const uh: f32 = u === 0 ? 10.0 : 5.0;
      const maxHp: i32 = gUnitMaxHp[u];
      const baseHp: i32 = gUnitHp[u];
      const pulse: i32 = toI32((frameIdx + u * 7) % 80) - 40;
      let curHp: i32 = baseHp + pulse;
      if (curHp < 60) curHp = 60;
      if (curHp > maxHp) curHp = maxHp;
      const fillW: f32 = uw * (toF32(curHp) / toF32(maxHp));

      // Background bar
      w.writeU8(CMD_OVERLAY_RECT);
      w.writeF32LE(ux);
      w.writeF32LE(uy);
      w.writeF32LE(uw);
      w.writeF32LE(uh);
      w.writeF32LE(2.0);
      w.writeU32LE(barBgCol);

      // Foreground HP fill
      const fillCol: u32 = u === 0 ? bossHpCol : (gUnitHostile[u] !== 0 ? enemyHpCol : allyHpCol);
      w.writeU8(CMD_OVERLAY_RECT);
      w.writeF32LE(ux);
      w.writeF32LE(uy);
      w.writeF32LE(fillW);
      w.writeF32LE(uh);
      w.writeF32LE(2.0);
      w.writeU32LE(fillCol);
    }

    // 2. 208 active floating combat numbers & hit-impact sparks (pre-allocated fixed arrays)
    const pillBgCol: u32 = packRgba(10, 18, 34, 195);
    const dmgCol: u32 = packRgba(252, 165, 165, 255);
    const critCol: u32 = packRgba(250, 204, 21, 255);
    const healCol: u32 = packRgba(74, 222, 128, 255);
    const sparkDmgCol: u32 = packRgba(239, 68, 68, 170);
    const sparkCritCol: u32 = packRgba(250, 204, 21, 205);
    const sparkHealCol: u32 = packRgba(52, 211, 153, 185);

    for (let i: u32 = 0; i < FLOATING_NUM_COUNT; i = i + 1) {
      const phase: u32 = (frameIdx + gDmgPhaseOffset[i]) % 64;
      const lift: f32 = toF32(phase) * gDmgSpeed[i];
      const px: f32 = gDmgBaseX[i];
      const py: f32 = gDmgBaseY[i] - lift;
      const kind: u8 = gDmgKind[i];

      if (i < 16) {
        // Prominent foreground floating combat number popup
        const amt: i32 = gDmgAmount[i];
        const col: u32 = kind === 1 ? critCol : (kind === 2 ? healCol : dmgCol);
        const fontSz: f32 = kind === 1 ? 13.0 : 11.0;

        w.writeU8(CMD_OVERLAY_RECT);
        w.writeF32LE(px - 4.0);
        w.writeF32LE(py - 2.0);
        w.writeF32LE(44.0);
        w.writeF32LE(17.0);
        w.writeF32LE(3.0);
        w.writeU32LE(pillBgCol);

        ddWriteTextInt(w, px, py, fontSz, col, amt, amt >= 0);
      } else {
        // Active floating hit-spark / damage tick particle for entries 16..207
        const sparkCol: u32 = kind === 1 ? sparkCritCol : (kind === 2 ? sparkHealCol : sparkDmgCol);
        const radius: f32 = kind === 1 ? 2.6 : 1.8;
        w.writeU8(CMD_OVERLAY_CIRCLE);
        w.writeF32LE(px + 8.0);
        w.writeF32LE(py + 6.0);
        w.writeF32LE(radius);
        w.writeU32LE(sparkCol);
      }
    }

    // 3. 6 skill cooldown overlays aligned over bottom hotbar #skill-1..6
    const cdVeilCol: u32 = packRgba(6, 12, 24, 178);
    const cdEdgeCol: u32 = packRgba(56, 189, 248, 235);
    const cdTextCol: u32 = packRgba(248, 250, 252, 255);
    for (let s: u32 = 0; s < SKILL_COUNT; s = s + 1) {
      let cd: i32 = gSkillCdFrames[s];
      if (cd > 0) {
        const maxCd: i32 = gSkillMaxCdFrames[s];
        const ratio: f32 = toF32(cd) / toF32(maxCd);
        const sx: f32 = 20.0 + toF32(s) * 74.0;
        const sy: f32 = 538.0;
        const veilH: f32 = 44.0 * ratio;

        // Cooldown sweep veil
        w.writeU8(CMD_OVERLAY_RECT);
        w.writeF32LE(sx);
        w.writeF32LE(sy);
        w.writeF32LE(68.0);
        w.writeF32LE(veilH);
        w.writeF32LE(4.0);
        w.writeU32LE(cdVeilCol);

        // Bright progress sweep edge
        w.writeU8(CMD_OVERLAY_RECT);
        w.writeF32LE(sx);
        w.writeF32LE(sy + veilH - 2.0);
        w.writeF32LE(68.0);
        w.writeF32LE(2.0);
        w.writeF32LE(1.0);
        w.writeU32LE(cdEdgeCol);

        // Remaining seconds counter
        const secRem: i32 = (cd + 59) / 60;
        ddWriteTextInt(w, sx + 48.0, sy + 14.0, 12.0, cdTextCol, secRem, false);

        // Tick down cooldown (cycle back on 0 during continuous demo stress so overlays stay live)
        cd = cd - 1;
        gSkillCdFrames[s] = cd > 0 ? cd : (s === 1 || s === 2 || s === 4 ? maxCd : 0);
      }
    }

    // 4. Live minimap radar dots (32 orbiting units + center player marker + axis lines)
    if (gRadarEnabled) {
      const rCx: f32 = 683.0;
      const rCy: f32 = 524.0;
      const axisCol: u32 = packRgba(37, 67, 110, 150);

      // Subtle radar crosshairs
      w.writeU8(CMD_OVERLAY_RECT);
      w.writeF32LE(rCx - 54.0);
      w.writeF32LE(rCy - 0.5);
      w.writeF32LE(108.0);
      w.writeF32LE(1.0);
      w.writeF32LE(0.0);
      w.writeU32LE(axisCol);

      w.writeU8(CMD_OVERLAY_RECT);
      w.writeF32LE(rCx - 0.5);
      w.writeF32LE(rCy - 50.0);
      w.writeF32LE(1.0);
      w.writeF32LE(100.0);
      w.writeF32LE(0.0);
      w.writeU32LE(axisCol);

      // Player center marker
      w.writeU8(CMD_OVERLAY_CIRCLE);
      w.writeF32LE(rCx);
      w.writeF32LE(rCy);
      w.writeF32LE(4.0);
      w.writeU32LE(packRgba(56, 189, 248, 255));

      const rHostileCol: u32 = packRgba(239, 68, 68, 235);
      const rAllyCol: u32 = packRgba(34, 197, 94, 235);
      const rEliteCol: u32 = packRgba(250, 204, 21, 250);

      for (let r: u32 = 0; r < RADAR_DOT_COUNT; r = r + 1) {
        const ang: f32 = gRadarAngle[r] + gRadarSpeed[r] * tF;
        const dist: f32 = gRadarRadius[r];
        const bx: f32 = rCx + toF32(Math.cos(toF64(ang))) * dist;
        const by: f32 = rCy + toF32(Math.sin(toF64(ang))) * dist * 0.88;
        const kind: u8 = gRadarKind[r];
        const col: u32 = kind === 2 ? rEliteCol : (kind === 0 ? rAllyCol : rHostileCol);
        const rad: f32 = kind === 2 ? 3.2 : 2.3;

        w.writeU8(CMD_OVERLAY_CIRCLE);
        w.writeF32LE(bx);
        w.writeF32LE(by);
        w.writeF32LE(rad);
        w.writeU32LE(col);
      }
    }

    const written: u32 = w.offset;
    ddFlushScratch(viewId, scratch, written);
    return written;
  });
}

@no_alloc
@no_gc
export function stepCombatOverlayFrames(viewId: u32, count: u32): u32 {
  let totalBytes: u32 = 0;
  for (let i: u32 = 0; i < count; i = i + 1) {
    gCombatFrameTick = gCombatFrameTick + 1;
    totalBytes = totalBytes + encodeCombatOverlayFrame(viewId, gCombatFrameTick);
  }
  return totalBytes;
}
