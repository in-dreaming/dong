// SPDX-License-Identifier: MIT
// Flagship Game UI Demo: 10,000-Item Virtualized RPG Inventory + Variable-Height Combat Log
// + Skill Hotbar + 0-GC 200+ Entity Direct Draw Combat Overlay.

import {
  Document,
  Element,
  Signal,
  UiEvent,
  VirtualList,
  VirtualListConfig,
  hostDefaultViewId,
  hostFlushCmds,
  registerApp,
  setFrameHandler,
} from "@dong/ui";

import {
  encodeCombatOverlayFrame,
  initCombatOverlayState,
  isOverlayEnabled,
  isRadarEnabled,
  setOverlayEnabled,
  setRadarEnabled,
  stepCombatOverlayFrames,
  triggerCombatBurst,
  triggerCombatHeal,
  triggerSkillCooldown,
} from "./combat_overlay";

// ============================================================================
// Data Models
// ============================================================================

const INVENTORY_TOTAL: u32 = 10000;
const RARITY_ALL: i32 = 0;
const RARITY_COMMON: i32 = 1;
const RARITY_RARE: i32 = 2;
const RARITY_EPIC: i32 = 3;
const RARITY_LEGENDARY: i32 = 4;

const LOG_CH_ALL: i32 = 0;
const LOG_CH_COMBAT: i32 = 1;
const LOG_CH_LOOT: i32 = 2;

const PREFIXES: string[] = [
  "Astral",
  "Ember",
  "Frost",
  "Shadow",
  "Titan",
  "Venom",
  "Storm",
  "Runic",
];

const BASES: string[] = [
  "Blade",
  "Helm",
  "Aegis",
  "Greaves",
  "Signet",
  "Relic",
  "Glaive",
  "Mantle",
];

const SLOTS: string[] = [
  "Weapon",
  "Head",
  "Chest",
  "Legs",
  "Ring",
  "Trinket",
];

const RARITY_NAMES: string[] = [
  "All",
  "Common",
  "Rare",
  "Epic",
  "Legendary",
];

const RARITY_COLORS: string[] = [
  "#e2e8f0",
  "#94a3b8",
  "#60a5fa",
  "#c084fc",
  "#fbbf24",
];

const SKILL_NAMES: string[] = [
  "Astral Slash",
  "Solar Nova",
  "Titan Aegis",
  "Phase Blink",
  "Runic Smite",
  "Valkyrie Ult",
];

class RpgItem {
  id: i32;
  rarity: u8;
  slotKind: u8;
  prefixIdx: u8;
  baseIdx: u8;
  ilvl: u16;
  power: i32;

  constructor(
    id: i32,
    rarity: u8,
    slotKind: u8,
    prefixIdx: u8,
    baseIdx: u8,
    ilvl: u16,
    power: i32,
  ) {
    this.id = id;
    this.rarity = rarity;
    this.slotKind = slotKind;
    this.prefixIdx = prefixIdx;
    this.baseIdx = baseIdx;
    this.ilvl = ilvl;
    this.power = power;
  }
}

class CombatLogEntry {
  id: i32;
  channel: i32; // 1=Combat, 2=Loot
  stamp: string;
  tag: string;
  body: string;
  color: string;
  height: f32;

  constructor(
    id: i32,
    channel: i32,
    stamp: string,
    tag: string,
    body: string,
    color: string,
    height: f32,
  ) {
    this.id = id;
    this.channel = channel;
    this.stamp = stamp;
    this.tag = tag;
    this.body = body;
    this.color = color;
    this.height = height;
  }
}

// ============================================================================
// Application State
// ============================================================================

let gDoc: Document | null = null;
let gHudViewId: u32 = 1;

let gAllItems: RpgItem[] = [];
let gFilteredItems: RpgItem[] = [];
let gInvList: VirtualList<RpgItem> | null = null;
let gInvPoolCapacity: u32 = 0;

// Cached child elements per pooled inventory row (O(viewport), <= 40 slots)
let gInvSlotRows: Element[] = [];
let gInvSlotDots: Element[] = [];
let gInvSlotNames: Element[] = [];
let gInvSlotIlvls: Element[] = [];
let gInvSlotPwrs: Element[] = [];
let gInvSlotBoundIdx: i32[] = [];
let gInvSlotBoundId: i32[] = [];

// Variable-height combat log state
let gAllLogs: CombatLogEntry[] = [];
let gFilteredLogs: CombatLogEntry[] = [];
let gLogList: VirtualList<CombatLogEntry> | null = null;
let gLogPoolCapacity: u32 = 0;
let gLogSlotRows: Element[] = [];
let gLogSlotTags: Element[] = [];
let gLogSlotStamps: Element[] = [];
let gLogSlotBodies: Element[] = [];

// Reactive Signals
let gHpSig: Signal<i32> | null = null;
let gMpSig: Signal<i32> | null = null;
let gGoldSig: Signal<i32> | null = null;
let gRaritySig: Signal<i32> | null = null;
let gLogChannelSig: Signal<i32> | null = null;
let gActiveSkillSig: Signal<i32> | null = null;
let gSelectedItemId: i32 = 1;
let gSearchQuery: string = "";
let gAmberTheme: bool = false;
let gSettingsOpen: bool = false;

// ============================================================================
// String / Item Helpers (Allocation-Light)
// ============================================================================

function toLowerAscii(c: i32): i32 {
  if (c >= 65 && c <= 90) {
    return c + 32;
  }
  return c;
}

function containsAsciiCI(haystack: string, needle: string): bool {
  const hLen: i32 = toI32(haystack.length);
  const nLen: i32 = toI32(needle.length);
  if (nLen === 0) {
    return true;
  }
  if (nLen > hLen) {
    return false;
  }
  const limit: i32 = hLen - nLen;
  for (let i: i32 = 0; i <= limit; i = i + 1) {
    let matched: bool = true;
    for (let j: i32 = 0; j < nLen; j = j + 1) {
      if (toLowerAscii(toI32(haystack.charCodeAt(i + j))) !== toLowerAscii(toI32(needle.charCodeAt(j)))) {
        matched = false;
        break;
      }
    }
    if (matched) {
      return true;
    }
  }
  return false;
}

function parsePositiveIntQuery(q: string): i32 {
  const len: i32 = toI32(q.length);
  if (len === 0) {
    return -1;
  }
  let start: i32 = 0;
  if (toI32(q.charCodeAt(0)) === 35) { // '#'
    start = 1;
  }
  if (start >= len) {
    return -1;
  }
  let acc: i32 = 0;
  for (let i: i32 = start; i < len; i = i + 1) {
    const b: i32 = toI32(q.charCodeAt(i));
    if (b < 48 || b > 57) {
      return -1;
    }
    acc = acc * 10 + (b - 48);
  }
  return acc;
}

function formatItemName(item: RpgItem): string {
  return `${PREFIXES[item.prefixIdx]} ${BASES[item.baseIdx]} #${item.id}`;
}

function generateInventoryItems(): void {
  gAllItems = [];
  for (let i: u32 = 0; i < INVENTORY_TOTAL; i = i + 1) {
    const m: u32 = i % 20;
    let rarity: u8 = 1; // Common (5000 items: m 10..19)
    if (m === 0) {
      rarity = 4; // Legendary (500 items)
    } else if (m <= 3) {
      rarity = 3; // Epic (1500 items)
    } else if (m <= 9) {
      rarity = 2; // Rare (3000 items)
    }
    const slotKind: u8 = wrapU8(i % 6);
    const prefixIdx: u8 = wrapU8((i * 3 + toU32(rarity)) % 8);
    const baseIdx: u8 = wrapU8((i * 7 + toU32(slotKind)) % 8);
    const ilvl: u16 = toU16(20 + (i % 75));
    const power: i32 = toI32(40 + toU32(rarity) * 65 + (i % 90));
    gAllItems.push(new RpgItem(toI32(i + 1), rarity, slotKind, prefixIdx, baseIdx, ilvl, power));
  }
}

function generateCombatLogs(): void {
  gAllLogs = [];
  for (let i: u32 = 0; i < 80; i = i + 1) {
    const isLoot: bool = (i % 3) === 2;
    const isLong: bool = (i % 2) === 0;
    const minVal: u32 = 12 + (i / 10);
    const secVal: u32 = (i * 7) % 60;
    const secStr: string = secVal < 10 ? `0${secVal}` : `${secVal}`;
    const stamp: string = `${minVal}:${secStr}`;
    if (isLoot) {
      const itemRef: RpgItem = gAllItems[(i * 20) % INVENTORY_TOTAL];
      const name: string = formatItemName(itemRef);
      const body: string = isLong
        ? `Looted ${name} (iLv ${itemRef.ilvl}) from Citadel Cache.`
        : `Acquired ${name}`;
      gAllLogs.push(
        new CombatLogEntry(
          toI32(i + 1),
          LOG_CH_LOOT,
          stamp,
          "LOOT",
          body,
          "#fbbf24",
          isLong ? 46.0 : 34.0,
        ),
      );
    } else {
      const dmg: i32 = toI32(180 + ((i * 53) % 720));
      const skill: string = SKILL_NAMES[i % 6];
      const body: string = isLong
        ? `CRIT! ${skill} struck Ashen Overlord for -${dmg} dmg!`
        : `${skill} hit target for -${dmg}.`;
      gAllLogs.push(
        new CombatLogEntry(
          toI32(i + 1),
          LOG_CH_COMBAT,
          stamp,
          isLong ? "CRIT" : "HIT",
          body,
          isLong ? "#f87171" : "#93c5fd",
          isLong ? 46.0 : 34.0,
        ),
      );
    }
  }
}

// ============================================================================
// Inventory Detail & Filtering
// ============================================================================

function renderDetailPanel(item: RpgItem): void {
  const doc = gDoc;
  if (doc === null) {
    return;
  }
  const rarIdx: u32 = toU32(item.rarity);
  const color: string = RARITY_COLORS[rarIdx];
  const rarName: string = RARITY_NAMES[rarIdx];
  const slotName: string = SLOTS[item.slotKind];

  const nameEl = doc.mustById("detail-name");
  nameEl.setText(formatItemName(item));
  nameEl.setStyle("color", color);

  doc.mustById("detail-meta").setText(`${rarName} | ${slotName} | iLv ${item.ilvl}`);

  const critPct: i32 = toI32(item.rarity) * 3 + (item.id % 7);
  const spdBonus: i32 = 4 + (item.id % 15);
  doc.mustById("detail-stats").setText(`PWR +${item.power} | CRIT +${critPct}% | SPD +${spdBonus}`);
  doc.mustById("detail-desc").setText(`Slot #${item.id} bound via O(viewport) VirtualList pool.`);
}

function selectInventoryIndex(filteredIdx: i32): void {
  if (filteredIdx < 0 || filteredIdx >= toI32(gFilteredItems.length)) {
    return;
  }
  const item: RpgItem = gFilteredItems[toU32(filteredIdx)];
  gSelectedItemId = item.id;
  renderDetailPanel(item);
  const vl = gInvList;
  if (vl !== null) {
    vl.refreshVisible();
  }
}

function updateRarityPillStyles(rarity: i32): void {
  const doc = gDoc;
  if (doc === null) {
    return;
  }
  const ids: string[] = [
    "filter-all",
    "filter-common",
    "filter-rare",
    "filter-epic",
    "filter-legendary",
  ];
  for (let r: i32 = 0; r < 5; r = r + 1) {
    const btn = doc.mustById(ids[toU32(r)]);
    if (r === rarity) {
      btn.addClass("active");
    } else {
      btn.removeClass("active");
    }
  }
}

function applyInventoryFilter(rarity: i32, query: string): i32 {
  const trimmed: string = query.trim();
  const hasQuery: bool = trimmed.length > 0;
  let prefixMask: i32 = 0;
  let baseMask: i32 = 0;
  let idQuery: i32 = -1;

  if (hasQuery) {
    idQuery = parsePositiveIntQuery(trimmed);
    for (let p: i32 = 0; p < 8; p = p + 1) {
      const bit: i32 = 1 << p;
      if (containsAsciiCI(PREFIXES[toU32(p)], trimmed)) {
        prefixMask = prefixMask | bit;
      }
      if (containsAsciiCI(BASES[toU32(p)], trimmed)) {
        baseMask = baseMask | bit;
      }
    }
  }

  const next: RpgItem[] = [];
  const total: u32 = toU32(gAllItems.length);
  for (let i: u32 = 0; i < total; i = i + 1) {
    const it: RpgItem = gAllItems[i];
    if (rarity !== RARITY_ALL && toI32(it.rarity) !== rarity) {
      continue;
    }
    if (hasQuery) {
      const pBit: i32 = 1 << toI32(it.prefixIdx);
      const bBit: i32 = 1 << toI32(it.baseIdx);
      const textHit: bool = ((prefixMask & pBit) !== 0) || ((baseMask & bBit) !== 0);
      const idHit: bool = idQuery > 0 && it.id === idQuery;
      if (!textHit && !idHit) {
        continue;
      }
    }
    next.push(it);
  }

  gFilteredItems = next;
  const vl = gInvList;
  if (vl !== null) {
    vl.setItems(gFilteredItems);
    vl.scrollToIndex(0);
    gInvPoolCapacity = vl.getPoolSize();
  }

  const doc = gDoc;
  if (doc !== null) {
    const count: i32 = toI32(gFilteredItems.length);
    doc.mustById("inv-count").setText(`${count}`);
    doc.mustById("inv-pool").setText(`Pool: ${gInvPoolCapacity}`);
    doc.mustById("hud-telemetry").setText(`${count} Items | Pool ${gInvPoolCapacity} | 0-GC`);
  }

  if (gFilteredItems.length > 0) {
    gSelectedItemId = gFilteredItems[0].id;
    renderDetailPanel(gFilteredItems[0]);
  }
  updateRarityPillStyles(rarity);
  return toI32(gFilteredItems.length);
}

// ============================================================================
// Inventory VirtualList Callbacks
// ============================================================================

function findInvSlotIndex(rowEl: Element, itemIndex: u32): u32 {
  const poolLen: u32 = toU32(gInvSlotRows.length);
  if (poolLen === 0) {
    return 0;
  }
  const modIdx: u32 = itemIndex % poolLen;
  if (gInvSlotRows[modIdx].nodeId === rowEl.nodeId) {
    return modIdx;
  }
  for (let s: u32 = 0; s < poolLen; s = s + 1) {
    if (gInvSlotRows[s].nodeId === rowEl.nodeId) {
      return s;
    }
  }
  return 0;
}

function createInvRow(slotIndex: u32): Element {
  const doc = gDoc;
  if (doc === null) {
    throw new Error("Document not initialized");
  }
  const row = doc.createElement("div");
  row.addClass("inv-row");

  const left = doc.createElement("div");
  left.addClass("inv-row-left");

  const dot = doc.createElement("div");
  dot.addClass("rarity-dot");

  const nameEl = doc.createElement("span");
  nameEl.addClass("inv-name");

  left.appendChild(dot);
  left.appendChild(nameEl);

  const right = doc.createElement("div");
  right.addClass("inv-right");

  const ilvlEl = doc.createElement("span");
  ilvlEl.addClass("inv-ilvl");

  const pwrEl = doc.createElement("span");
  pwrEl.addClass("inv-pwr");

  right.appendChild(ilvlEl);
  right.appendChild(pwrEl);

  row.appendChild(left);
  row.appendChild(right);

  gInvSlotRows.push(row);
  gInvSlotDots.push(dot);
  gInvSlotNames.push(nameEl);
  gInvSlotIlvls.push(ilvlEl);
  gInvSlotPwrs.push(pwrEl);
  gInvSlotBoundIdx.push(-1);
  gInvSlotBoundId.push(0);

  const capturedSlot: u32 = slotIndex;
  row.on("click", (_ev: UiEvent): void => {
    if (capturedSlot < toU32(gInvSlotBoundIdx.length)) {
      selectInventoryIndex(gInvSlotBoundIdx[capturedSlot]);
    }
  });

  return row;
}

function bindInvRow(rowEl: Element, item: RpgItem, itemIndex: u32): void {
  const s: u32 = findInvSlotIndex(rowEl, itemIndex);
  gInvSlotBoundIdx[s] = toI32(itemIndex);
  gInvSlotBoundId[s] = item.id;

  const col: string = RARITY_COLORS[toU32(item.rarity)];
  gInvSlotDots[s].setStyle("background-color", col);
  gInvSlotNames[s].setText(formatItemName(item));
  gInvSlotNames[s].setStyle("color", col);
  gInvSlotIlvls[s].setText(`i${item.ilvl}`);
  gInvSlotPwrs[s].setText(`+${item.power}`);

  if (item.id === gSelectedItemId) {
    rowEl.addClass("selected");
  } else {
    rowEl.removeClass("selected");
  }
}

// ============================================================================
// Variable-Height Combat Log VirtualList Callbacks
// ============================================================================

function findLogSlotIndex(rowEl: Element, itemIndex: u32): u32 {
  const poolLen: u32 = toU32(gLogSlotRows.length);
  if (poolLen === 0) {
    return 0;
  }
  const modIdx: u32 = itemIndex % poolLen;
  if (gLogSlotRows[modIdx].nodeId === rowEl.nodeId) {
    return modIdx;
  }
  for (let s: u32 = 0; s < poolLen; s = s + 1) {
    if (gLogSlotRows[s].nodeId === rowEl.nodeId) {
      return s;
    }
  }
  return 0;
}

function createLogRow(_slotIndex: u32): Element {
  const doc = gDoc;
  if (doc === null) {
    throw new Error("Document not initialized");
  }
  const row = doc.createElement("div");
  row.addClass("log-row");

  const head = doc.createElement("div");
  head.addClass("log-row-head");

  const tagEl = doc.createElement("span");
  const stampEl = doc.createElement("span");
  head.appendChild(tagEl);
  head.appendChild(stampEl);

  const bodyEl = doc.createElement("div");
  bodyEl.addClass("log-row-body");

  row.appendChild(head);
  row.appendChild(bodyEl);

  gLogSlotRows.push(row);
  gLogSlotTags.push(tagEl);
  gLogSlotStamps.push(stampEl);
  gLogSlotBodies.push(bodyEl);
  return row;
}

function bindLogRow(rowEl: Element, entry: CombatLogEntry, itemIndex: u32): void {
  const s: u32 = findLogSlotIndex(rowEl, itemIndex);
  gLogSlotTags[s].setText(entry.tag);
  gLogSlotTags[s].setStyle("color", entry.color);
  gLogSlotStamps[s].setText(entry.stamp);
  gLogSlotBodies[s].setText(entry.body);
  const hPx: i32 = toI32(entry.height);
  rowEl.setStyle("height", `${hPx}px`);
}

function applyLogChannelFilter(channel: i32): void {
  const next: CombatLogEntry[] = [];
  const len: u32 = toU32(gAllLogs.length);
  for (let i: u32 = 0; i < len; i = i + 1) {
    const e: CombatLogEntry = gAllLogs[i];
    if (channel === LOG_CH_ALL || e.channel === channel) {
      next.push(e);
    }
  }
  gFilteredLogs = next;

  const vl = gLogList;
  if (vl !== null) {
    vl.setItems(gFilteredLogs);
    const n: u32 = toU32(gFilteredLogs.length);
    for (let i: u32 = 0; i < n; i = i + 1) {
      vl.setMeasuredHeight(i, gFilteredLogs[i].height);
    }
    vl.scrollToIndex(0);
    gLogPoolCapacity = vl.getPoolSize();
  }

  const doc = gDoc;
  if (doc !== null) {
    doc.mustById("log-pool").setText(`Pool: ${gLogPoolCapacity}`);
    const tabIds: string[] = ["log-all", "log-combat", "log-loot"];
    for (let c: i32 = 0; c < 3; c = c + 1) {
      const btn = doc.mustById(tabIds[toU32(c)]);
      if (c === channel) {
        btn.addClass("active");
      } else {
        btn.removeClass("active");
      }
    }
  }
}

// ============================================================================
// Skill Hotbar & Settings Wiring
// ============================================================================

function activateSkill(slotZeroBased: i32): void {
  const skillSig = gActiveSkillSig;
  const mpSig = gMpSig;
  const goldSig = gGoldSig;
  if (skillSig === null || mpSig === null || goldSig === null) {
    return;
  }
  const idx: i32 = slotZeroBased < 0 ? 0 : (slotZeroBased > 5 ? 5 : slotZeroBased);
  skillSig.set(idx);
  triggerSkillCooldown(toU32(idx));
  const nextMp: i32 = mpSig.get() - 35;
  mpSig.set(nextMp < 0 ? 500 : nextMp);
  goldSig.set(goldSig.get() + 125);
  encodeCombatOverlayFrame(gHudViewId, 1);
}

function updateSettingsUi(): void {
  const doc = gDoc;
  if (doc === null) {
    return;
  }
  const drawer = doc.mustById("settings-drawer");
  const settingsBtn = doc.mustById("btn-settings");
  if (gSettingsOpen) {
    drawer.removeClass("hidden");
    settingsBtn.addClass("active");
  } else {
    drawer.addClass("hidden");
    settingsBtn.removeClass("active");
  }

  const ovBtn = doc.mustById("toggle-overlay");
  if (isOverlayEnabled()) {
    ovBtn.setText("ON");
    ovBtn.removeClass("off");
  } else {
    ovBtn.setText("OFF");
    ovBtn.addClass("off");
  }

  const thBtn = doc.mustById("toggle-theme");
  const topThemeBtn = doc.mustById("btn-theme");
  const bodyEl = doc.query("body");
  if (gAmberTheme) {
    thBtn.setText("ON");
    thBtn.removeClass("off");
    topThemeBtn.addClass("active");
    if (bodyEl !== null) bodyEl.addClass("theme-amber");
  } else {
    thBtn.setText("OFF");
    thBtn.addClass("off");
    topThemeBtn.removeClass("active");
    if (bodyEl !== null) bodyEl.removeClass("theme-amber");
  }

  const radBtn = doc.mustById("toggle-radar");
  if (isRadarEnabled()) {
    radBtn.setText("ON");
    radBtn.removeClass("off");
  } else {
    radBtn.setText("OFF");
    radBtn.addClass("off");
  }
}

// Zero-GC per-frame handler (delegates strictly to @no_alloc @no_gc stepCombatOverlayFrames)
function onHudFrame(viewId: u32, _dtMs: f32): void {
  stepCombatOverlayFrames(viewId, 1);
}

// ============================================================================
// Entrypoint
// ============================================================================

export function main(): i32 {
  initCombatOverlayState();
  generateInventoryItems();
  generateCombatLogs();

  registerApp((doc: Document): void => {
    gDoc = doc;
    gHudViewId = doc.viewId;

    const hp = new Signal<i32>(880);
    const mp = new Signal<i32>(360);
    const gold = new Signal<i32>(48920);
    const rarity = new Signal<i32>(RARITY_ALL);
    const logCh = new Signal<i32>(LOG_CH_ALL);
    const activeSkill = new Signal<i32>(0);

    gHpSig = hp;
    gMpSig = mp;
    gGoldSig = gold;
    gRaritySig = rarity;
    gLogChannelSig = logCh;
    gActiveSkillSig = activeSkill;

    const hpText = doc.mustById("hp-text");
    const hpFill = doc.mustById("hp-fill");
    const mpText = doc.mustById("mp-text");
    const mpFill = doc.mustById("mp-fill");
    const goldVal = doc.mustById("gold-value");

    hp.subscribe((val: i32): void => {
      hpText.setText(`${val}/1000`);
      const pct: i32 = val / 10;
      hpFill.setStyle("width", `${pct}%`);
    });

    mp.subscribe((val: i32): void => {
      mpText.setText(`${val}/500`);
      const pct: i32 = val / 5;
      mpFill.setStyle("width", `${pct}%`);
    });

    gold.subscribe((val: i32): void => {
      goldVal.setText(`${val} G`);
    });

    // 1. Mount 10,000-item Inventory VirtualList (fixed-height O(1), viewport=264px, row=30px, overscan=3 -> 15 slots)
    const invViewport = doc.mustById("inv-viewport");
    const invCfg = new VirtualListConfig<RpgItem>(invViewport, 30.0, 3, createInvRow, bindInvRow);
    invCfg.viewportHeight = 264.0;
    invCfg.minRowHeight = 30.0;
    const invList = new VirtualList<RpgItem>(invCfg);
    gInvList = invList;
    gInvPoolCapacity = invList.getPoolSize();

    rarity.subscribe((r: i32): void => {
      applyInventoryFilter(r, gSearchQuery);
    });

    const searchInput = doc.mustById("inv-search");
    searchInput.on("input", (_ev: UiEvent): void => {
      gSearchQuery = searchInput.getValue();
      applyInventoryFilter(rarity.get(), gSearchQuery);
    });

    doc.mustById("filter-all").on("click", (_ev: UiEvent): void => {
      rarity.set(RARITY_ALL);
    });
    doc.mustById("filter-common").on("click", (_ev: UiEvent): void => {
      rarity.set(RARITY_COMMON);
    });
    doc.mustById("filter-rare").on("click", (_ev: UiEvent): void => {
      rarity.set(RARITY_RARE);
    });
    doc.mustById("filter-epic").on("click", (_ev: UiEvent): void => {
      rarity.set(RARITY_EPIC);
    });
    doc.mustById("filter-legendary").on("click", (_ev: UiEvent): void => {
      rarity.set(RARITY_LEGENDARY);
    });

    // 2. Mount Variable-Height Combat Log VirtualList (Fenwick height tree, viewport=306px, minRow=32px, overscan=2 -> 14 slots)
    const logViewport = doc.mustById("log-viewport");
    const logCfg = new VirtualListConfig<CombatLogEntry>(logViewport, 38.0, 2, createLogRow, bindLogRow);
    logCfg.viewportHeight = 306.0;
    logCfg.minRowHeight = 32.0;
    logCfg.variableHeight = true;
    const logList = new VirtualList<CombatLogEntry>(logCfg);
    gLogList = logList;
    gLogPoolCapacity = logList.getPoolSize();

    logCh.subscribe((ch: i32): void => {
      applyLogChannelFilter(ch);
    });

    doc.mustById("log-all").on("click", (_ev: UiEvent): void => {
      logCh.set(LOG_CH_ALL);
    });
    doc.mustById("log-combat").on("click", (_ev: UiEvent): void => {
      logCh.set(LOG_CH_COMBAT);
    });
    doc.mustById("log-loot").on("click", (_ev: UiEvent): void => {
      logCh.set(LOG_CH_LOOT);
    });

    // 3. Skill Hotbar (1-6) + Burst/Heal
    const skillIds: string[] = [
      "skill-1",
      "skill-2",
      "skill-3",
      "skill-4",
      "skill-5",
      "skill-6",
    ];
    activeSkill.subscribe((cur: i32): void => {
      for (let i: i32 = 0; i < 6; i = i + 1) {
        const el = doc.mustById(skillIds[toU32(i)]);
        if (i === cur) {
          el.addClass("active");
        } else {
          el.removeClass("active");
        }
      }
    });
    for (let s: i32 = 0; s < 6; s = s + 1) {
      const slotIdx: i32 = s;
      doc.mustById(skillIds[toU32(s)]).on("click", (_ev: UiEvent): void => {
        activateSkill(slotIdx);
      });
    }

    doc.mustById("btn-burst").on("click", (_ev: UiEvent): void => {
      triggerCombatBurst();
      const nextHp: i32 = hp.get() - 80;
      hp.set(nextHp > 120 ? nextHp : 880);
      gold.set(gold.get() + 450);
      encodeCombatOverlayFrame(gHudViewId, 1);
    });

    doc.mustById("btn-heal").on("click", (_ev: UiEvent): void => {
      triggerCombatHeal();
      const nextHp: i32 = hp.get() + 140;
      hp.set(nextHp < 1000 ? nextHp : 1000);
      encodeCombatOverlayFrame(gHudViewId, 1);
    });

    // 4. Settings & Theme Controls
    doc.mustById("btn-settings").on("click", (_ev: UiEvent): void => {
      gSettingsOpen = !gSettingsOpen;
      updateSettingsUi();
    });
    doc.mustById("btn-close-settings").on("click", (_ev: UiEvent): void => {
      gSettingsOpen = false;
      updateSettingsUi();
    });
    doc.mustById("btn-theme").on("click", (_ev: UiEvent): void => {
      gAmberTheme = !gAmberTheme;
      updateSettingsUi();
    });
    doc.mustById("toggle-theme").on("click", (_ev: UiEvent): void => {
      gAmberTheme = !gAmberTheme;
      updateSettingsUi();
    });
    doc.mustById("toggle-overlay").on("click", (_ev: UiEvent): void => {
      setOverlayEnabled(!isOverlayEnabled());
      updateSettingsUi();
      encodeCombatOverlayFrame(gHudViewId, 0);
    });
    doc.mustById("toggle-radar").on("click", (_ev: UiEvent): void => {
      setRadarEnabled(!isRadarEnabled());
      updateSettingsUi();
      encodeCombatOverlayFrame(gHudViewId, 0);
    });

    updateSettingsUi();

    // 5. Register 0-GC per-frame combat overlay handler & render deterministic frame 0
    setFrameHandler(onHudFrame);
    encodeCombatOverlayFrame(gHudViewId, 0);
  });

  return toI32(gFilteredItems.length);
}

// ============================================================================
// Deterministic Test & Automation Hooks
// ============================================================================

/**
 * Steps N consecutive 0-GC Direct Draw combat overlay frames.
 * Performs 0 GenGc allocations across 1,000+ frames in both VM and AOT.
 * Returns total encoded command bytes flushed to host.
 */
export function tickCombatFrames(count: i32): i32 {
  const n: u32 = count > 0 ? toU32(count) : 1;
  const vid: u32 = gHudViewId > 0 ? gHudViewId : hostDefaultViewId();
  return toI32(stepCombatOverlayFrames(vid, n));
}

/** Returns constant O(viewport) DOM pool size of the 10,000-item inventory VirtualList. */
export function getInventoryPoolSize(): i32 {
  const vl = gInvList;
  return vl !== null ? toI32(vl.getPoolSize()) : 0;
}

/** Returns current filtered inventory item count (10000 initially). */
export function getInventoryCount(): i32 {
  return toI32(gFilteredItems.length);
}

/**
 * Scrolls inventory VirtualList to `index` and verifies the bound item in the pool slot.
 * Returns the bound item's ID (> 0) when index is covered by the rendered window, or -1 on mismatch.
 */
export function scrollInventoryTo(index: i32): i32 {
  const vl = gInvList;
  if (vl === null || gFilteredItems.length === 0) {
    return -1;
  }
  const maxIdx: i32 = toI32(gFilteredItems.length) - 1;
  const clamped: u32 = index < 0 ? 0 : (index > maxIdx ? toU32(maxIdx) : toU32(index));
  vl.scrollToIndex(clamped);
  hostFlushCmds();

  const start: u32 = vl.getVisibleRangeStart();
  const end: u32 = vl.getVisibleRangeEnd();
  if (clamped < start || clamped >= end) {
    return -1;
  }
  const poolSize: u32 = vl.getPoolSize();
  if (poolSize === 0) {
    return -1;
  }
  const slotIdx: u32 = clamped % poolSize;
  const expectedId: i32 = gFilteredItems[clamped].id;
  if (gInvSlotBoundIdx[slotIdx] !== toI32(clamped) || gInvSlotBoundId[slotIdx] !== expectedId) {
    return -1;
  }
  return expectedId;
}

/**
 * Filters inventory by rarity (0=All, 1=Common, 2=Rare, 3=Epic, 4=Legendary).
 * Returns the resulting filtered inventory item count.
 */
export function filterInventoryRarity(rarity: i32): i32 {
  const sig = gRaritySig;
  if (sig === null) {
    return 0;
  }
  const clamped: i32 = rarity < 0 ? 0 : (rarity > 4 ? 4 : rarity);
  sig.forceSet(clamped);
  hostFlushCmds();
  return toI32(gFilteredItems.length);
}

/** Returns variable-height combat log DOM pool size. */
export function getCombatLogPoolSize(): i32 {
  const vl = gLogList;
  return vl !== null ? toI32(vl.getPoolSize()) : 0;
}

/** Filters inventory by search query string and returns matching item count. */
export function searchInventory(query: string): i32 {
  gSearchQuery = query;
  const sig = gRaritySig;
  const curRarity: i32 = sig !== null ? sig.get() : RARITY_ALL;
  const count: i32 = applyInventoryFilter(curRarity, gSearchQuery);
  hostFlushCmds();
  return count;
}
