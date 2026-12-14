// SPDX-License-Identifier: MIT
// Virtualized scrolling list with O(viewport) DOM pooling, O(1) fixed-height mode,
// and O(log N) Fenwick-tree variable-height mode for @dong/ui.

import { Element } from "./dom";
import { UiEvent } from "./events";
import { hostCreateElement } from "./host";

function ceilDivU32(num: f32, denom: f32): u32 {
  if (num <= 0.0 || denom <= 0.0) {
    return 1;
  }
  const q: f64 = Math.ceil(toF64(num) / toF64(denom));
  if (q < 1.0) {
    return 1;
  }
  return toU32(q);
}

function lowbitU32(x: u32): u32 {
  return x & wrapU32((x ^ 0xFFFFFFFF) + 1);
}

export class VirtualListConfig<T> {
  container: Element;
  rowHeight: f32;
  overscan: u32;
  viewportHeight: f32;
  minRowHeight: f32;
  variableHeight: bool;
  createRow: (slotIndex: u32) => Element;
  bindRow: (rowEl: Element, item: T, itemIndex: u32) => void;

  constructor(
    container: Element,
    rowHeight: f32,
    overscan: u32,
    createRow: (slotIndex: u32) => Element,
    bindRow: (rowEl: Element, item: T, itemIndex: u32) => void,
  ) {
    this.container = container;
    this.rowHeight = rowHeight;
    this.overscan = overscan;
    this.viewportHeight = 0.0;
    this.minRowHeight = rowHeight > 0.0 ? rowHeight : 24.0;
    this.variableHeight = rowHeight <= 0.0;
    this.createRow = createRow;
    this.bindRow = bindRow;
  }
}

export class VirtualList<T> {
  private readonly config: VirtualListConfig<T>;
  private readonly container: Element;
  private readonly spacer: Element;

  private items: T[];
  private pool: Element[];
  private slotBoundItem: i32[];
  private slotBoundY: f32[];
  private slotVisible: bool[];

  private viewportHeightVal: f32;
  private scrollTopVal: f32;
  private totalHeightVal: f32;
  private visibleStart: u32;
  private visibleEnd: u32;
  private focusedIndex: i32;

  private variableMode: bool;
  private fenwickReady: bool;
  private heights: f32[];
  private bit: f32[];

  private unsubWheel: (() => void) | null;
  private unsubScroll: (() => void) | null;
  private unsubKeyDown: (() => void) | null;

  constructor(config: VirtualListConfig<T>) {
    this.config = config;
    this.container = config.container;
    this.items = [];
    this.pool = [];
    this.slotBoundItem = [];
    this.slotBoundY = [];
    this.slotVisible = [];

    let vpH: f32 = config.viewportHeight;
    if (vpH <= 0.0) {
      const measured: f32 = toF32(this.container.clientHeight());
      vpH = measured > 0.0 ? measured : 360.0;
    }
    this.viewportHeightVal = vpH;
    this.scrollTopVal = 0.0;
    this.totalHeightVal = 0.0;
    this.visibleStart = 0;
    this.visibleEnd = 0;
    this.focusedIndex = -1;

    this.variableMode = config.variableHeight || config.rowHeight <= 0.0;
    this.fenwickReady = false;
    this.heights = [];
    this.bit = [];

    this.unsubWheel = null;
    this.unsubScroll = null;
    this.unsubKeyDown = null;

    this.container.setStyle("position", "relative");
    this.container.setStyle("overflow-y", "auto");

    const spacerId: u64 = hostCreateElement(this.container.viewId, "div");
    this.spacer = new Element(this.container.viewId, spacerId);
    this.spacer.setStyle("position", "relative");
    this.spacer.setStyle("width", "100%");
    this.spacer.setStyle("height", "0px");
    this.container.appendChild(this.spacer);

    this.syncPoolCapacity();

    this.unsubWheel = this.container.on("wheel", (ev: UiEvent): void => {
      if (ev.deltaY !== 0.0) {
        this.handleWheel(ev.deltaY);
        ev.preventDefault();
      }
    });

    this.unsubScroll = this.container.on("scroll", (_ev: UiEvent): void => {
      const top: f32 = toF32(this.container.scrollTop());
      this.onScroll(top);
    });

    this.unsubKeyDown = this.container.on("keydown", (ev: UiEvent): void => {
      if (this.handleKeyDown(ev.key)) {
        ev.preventDefault();
      }
    });
  }

  private effectiveMinRowHeight(): f32 {
    if (this.config.minRowHeight > 1.0) {
      return this.config.minRowHeight;
    }
    if (this.config.rowHeight > 1.0) {
      return this.config.rowHeight;
    }
    return 24.0;
  }

  private estimatedRowHeight(): f32 {
    if (this.config.rowHeight > 1.0) {
      return this.config.rowHeight;
    }
    return this.effectiveMinRowHeight();
  }

  private computeTargetPoolSize(): u32 {
    const visibleSlots: u32 = ceilDivU32(this.viewportHeightVal, this.effectiveMinRowHeight());
    return visibleSlots + this.config.overscan * 2;
  }

  private syncPoolCapacity(): void {
    const target: u32 = this.computeTargetPoolSize();
    const curLen: u32 = toU32(this.pool.length);

    if (curLen < target) {
      for (let s: u32 = curLen; s < target; s = s + 1) {
        const rowEl: Element = this.config.createRow(s);
        rowEl.setStyle("position", "absolute");
        rowEl.setStyle("top", "0px");
        rowEl.setStyle("left", "0px");
        rowEl.setStyle("right", "0px");
        rowEl.setStyle("visibility", "hidden");
        rowEl.setStyle("pointer-events", "none");
        this.spacer.appendChild(rowEl);
        this.pool.push(rowEl);
        this.slotBoundItem.push(-1);
        this.slotBoundY.push(-1.0);
        this.slotVisible.push(false);
      }
    } else if (curLen > target) {
      while (toU32(this.pool.length) > target) {
        const lastIdx: u32 = toU32(this.pool.length) - 1;
        this.pool[lastIdx].remove();
        this.pool.pop();
        this.slotBoundItem.pop();
        this.slotBoundY.pop();
        this.slotVisible.pop();
      }
    }
  }

  private buildFenwick(): void {
    const n: u32 = toU32(this.items.length);
    const est: f32 = this.estimatedRowHeight();
    this.heights = [];
    this.bit = [0.0];
    for (let i: u32 = 0; i < n; i = i + 1) {
      this.heights.push(est);
      this.bit.push(est);
    }
    for (let i: u32 = 1; i <= n; i = i + 1) {
      const parent: u32 = i + lowbitU32(i);
      if (parent <= n) {
        this.bit[parent] = this.bit[parent] + this.bit[i];
      }
    }
    this.totalHeightVal = toF32(n) * est;
    this.fenwickReady = true;
  }

  private bitAdd(index0: u32, delta: f32): void {
    const n: u32 = toU32(this.heights.length);
    let i: u32 = index0 + 1;
    while (i <= n) {
      this.bit[i] = this.bit[i] + delta;
      i = i + lowbitU32(i);
    }
  }

  private bitPrefixSum(count: u32): f32 {
    let sum: f32 = 0.0;
    let i: u32 = count;
    while (i > 0) {
      sum = sum + this.bit[i];
      i = i - lowbitU32(i);
    }
    return sum;
  }

  private bitFindIndexByOffset(y: f32): u32 {
    const n: u32 = toU32(this.heights.length);
    if (n === 0 || y <= 0.0) {
      return 0;
    }
    let pos: u32 = 0;
    let acc: f32 = 0.0;
    let step: u32 = 1;
    while ((step << 1) <= n) {
      step = step << 1;
    }
    while (step > 0) {
      const next: u32 = pos + step;
      if (next <= n && acc + this.bit[next] <= y) {
        acc = acc + this.bit[next];
        pos = next;
      }
      step = step >>> 1;
    }
    if (pos >= n) {
      return n - 1;
    }
    return pos;
  }

  private updateSpacerHeight(): void {
    const px: i32 = toI32(Math.ceil(toF64(this.totalHeightVal)));
    this.spacer.setStyle("height", `${px}px`);
  }

  private clampScrollTop(raw: f32): f32 {
    let maxScroll: f32 = this.totalHeightVal - this.viewportHeightVal;
    if (maxScroll < 0.0) {
      maxScroll = 0.0;
    }
    if (raw < 0.0) {
      return 0.0;
    }
    if (raw > maxScroll) {
      return maxScroll;
    }
    return raw;
  }

  private findIndexAtOffset(y: f32): u32 {
    const n: u32 = toU32(this.items.length);
    if (n === 0 || y <= 0.0) {
      return 0;
    }
    if (!this.variableMode) {
      const rh: f32 = this.estimatedRowHeight();
      const idx: u32 = toU32(Math.floor(toF64(y) / toF64(rh)));
      return idx >= n ? n - 1 : idx;
    }
    if (!this.fenwickReady) {
      this.buildFenwick();
    }
    return this.bitFindIndexByOffset(y);
  }

  getItemOffset(index: u32): f32 {
    const n: u32 = toU32(this.items.length);
    if (n === 0 || index === 0) {
      return 0.0;
    }
    const clamped: u32 = index > n ? n : index;
    if (!this.variableMode) {
      return toF32(clamped) * this.estimatedRowHeight();
    }
    if (!this.fenwickReady) {
      this.buildFenwick();
    }
    return this.bitPrefixSum(clamped);
  }

  getItemHeight(index: u32): f32 {
    const n: u32 = toU32(this.items.length);
    if (!this.variableMode || !this.fenwickReady || index >= n) {
      return this.estimatedRowHeight();
    }
    return this.heights[index];
  }

  private renderWindow(forceRebind: bool): void {
    const n: u32 = toU32(this.items.length);
    const poolSize: u32 = toU32(this.pool.length);

    if (n === 0 || poolSize === 0) {
      this.visibleStart = 0;
      this.visibleEnd = 0;
      for (let s: u32 = 0; s < poolSize; s = s + 1) {
        if (this.slotVisible[s]) {
          this.pool[s].setStyle("visibility", "hidden");
          this.pool[s].setStyle("pointer-events", "none");
          this.slotVisible[s] = false;
          this.slotBoundItem[s] = -1;
        }
      }
      return;
    }

    const firstVis: u32 = this.findIndexAtOffset(this.scrollTopVal);
    const bottomY: f32 = this.scrollTopVal + this.viewportHeightVal;
    const lastVis: u32 = this.findIndexAtOffset(bottomY);

    const overscan: u32 = this.config.overscan;
    const startIdx: u32 = firstVis > overscan ? firstVis - overscan : 0;
    let endIdx: u32 = lastVis + 1 + overscan;
    if (endIdx > n) {
      endIdx = n;
    }
    if (endIdx - startIdx > poolSize) {
      endIdx = startIdx + poolSize;
    }

    this.visibleStart = startIdx;
    this.visibleEnd = endIdx;

    const usedCount: u32 = endIdx - startIdx;
    for (let itemIdx: u32 = startIdx; itemIdx < endIdx; itemIdx = itemIdx + 1) {
      const slotIdx: u32 = itemIdx % poolSize;
      const slotEl: Element = this.pool[slotIdx];
      const itemIdxI32: i32 = toI32(itemIdx);

      if (forceRebind || this.slotBoundItem[slotIdx] !== itemIdxI32) {
        this.config.bindRow(slotEl, this.items[itemIdx], itemIdx);
        this.slotBoundItem[slotIdx] = itemIdxI32;
      }

      if (!this.slotVisible[slotIdx]) {
        slotEl.setStyle("visibility", "visible");
        slotEl.setStyle("pointer-events", "auto");
        this.slotVisible[slotIdx] = true;
      }

      const y: f32 = this.getItemOffset(itemIdx);
      if (forceRebind || this.slotBoundY[slotIdx] !== y) {
        const yPx: i32 = toI32(Math.round(toF64(y)));
        slotEl.setStyle("transform", `translateY(${yPx}px)`);
        this.slotBoundY[slotIdx] = y;
      }
    }

    // Hide any pool slots not covered by [startIdx, endIdx)
    if (usedCount < poolSize) {
      for (let s: u32 = 0; s < poolSize; s = s + 1) {
        const bound: i32 = this.slotBoundItem[s];
        const inRange: bool = bound >= toI32(startIdx) && bound < toI32(endIdx);
        if (!inRange) {
          if (this.slotVisible[s]) {
            this.pool[s].setStyle("visibility", "hidden");
            this.pool[s].setStyle("pointer-events", "none");
            this.slotVisible[s] = false;
          }
          this.slotBoundItem[s] = -1;
        }
      }
    }
  }

  setItems(items: T[]): void {
    this.items = items;
    const n: u32 = toU32(this.items.length);

    if (this.variableMode) {
      this.buildFenwick();
    } else {
      this.fenwickReady = false;
      this.heights = [];
      this.bit = [];
      this.totalHeightVal = toF32(n) * this.estimatedRowHeight();
    }

    if (this.focusedIndex >= toI32(n)) {
      this.focusedIndex = n > 0 ? toI32(n) - 1 : -1;
    }

    this.updateSpacerHeight();
    this.scrollTopVal = this.clampScrollTop(this.scrollTopVal);
    this.renderWindow(true);
  }

  setMeasuredHeight(index: u32, height: f32): void {
    const n: u32 = toU32(this.items.length);
    if (index >= n) {
      return;
    }
    const minH: f32 = this.effectiveMinRowHeight();
    const clampedH: f32 = height > minH ? height : minH;

    if (!this.variableMode) {
      this.variableMode = true;
      this.buildFenwick();
    } else if (!this.fenwickReady) {
      this.buildFenwick();
    }

    const oldH: f32 = this.heights[index];
    const delta: f32 = clampedH - oldH;
    if (delta > -0.25 && delta < 0.25) {
      return;
    }

    this.heights[index] = clampedH;
    this.bitAdd(index, delta);
    this.totalHeightVal = this.totalHeightVal + delta;
    this.updateSpacerHeight();
    this.scrollTopVal = this.clampScrollTop(this.scrollTopVal);
    this.renderWindow(false);
  }

  measureVisibleHeights(): void {
    const poolSize: u32 = toU32(this.pool.length);
    if (poolSize === 0) {
      return;
    }
    for (let itemIdx: u32 = this.visibleStart; itemIdx < this.visibleEnd; itemIdx = itemIdx + 1) {
      const slotIdx: u32 = itemIdx % poolSize;
      const measured: f32 = toF32(this.pool[slotIdx].offsetHeight());
      if (measured > 0.0) {
        this.setMeasuredHeight(itemIdx, measured);
      }
    }
  }

  onScroll(scrollTop: f32): void {
    const clamped: f32 = this.clampScrollTop(scrollTop);
    if (clamped === this.scrollTopVal && this.visibleEnd > this.visibleStart) {
      return;
    }
    this.scrollTopVal = clamped;
    this.renderWindow(false);
  }

  scrollToIndex(index: u32): void {
    const n: u32 = toU32(this.items.length);
    if (n === 0) {
      return;
    }
    const clampedIdx: u32 = index >= n ? n - 1 : index;
    const targetY: f32 = this.clampScrollTop(this.getItemOffset(clampedIdx));
    this.scrollTopVal = targetY;
    this.container.setScroll(targetY, 0.0);
    this.renderWindow(false);
  }

  setViewportHeight(height: f32): void {
    if (height <= 0.0 || height === this.viewportHeightVal) {
      return;
    }
    this.viewportHeightVal = height;
    this.syncPoolCapacity();
    this.scrollTopVal = this.clampScrollTop(this.scrollTopVal);
    this.renderWindow(true);
  }

  refreshVisible(): void {
    this.renderWindow(true);
  }

  getPoolSize(): u32 {
    return toU32(this.pool.length);
  }

  getVisibleRangeStart(): u32 {
    return this.visibleStart;
  }

  getVisibleRangeEnd(): u32 {
    return this.visibleEnd;
  }

  getScrollTop(): f32 {
    return this.scrollTopVal;
  }

  getTotalHeight(): f32 {
    return this.totalHeightVal;
  }

  getItemCount(): u32 {
    return toU32(this.items.length);
  }

  getFocusedIndex(): i32 {
    return this.focusedIndex;
  }

  setFocusedIndex(index: i32): void {
    const n: i32 = toI32(this.items.length);
    if (n === 0 || index < 0) {
      this.focusedIndex = -1;
      return;
    }
    this.focusedIndex = index >= n ? n - 1 : index;
  }

  handleWheel(deltaY: f32): void {
    // Dong scroll convention: deltaY > 0 scrolls down (increases scrollTop).
    const absD: f32 = deltaY < 0.0 ? -deltaY : deltaY;
    const stepPx: f32 = absD <= 10.0 ? deltaY * this.estimatedRowHeight() : deltaY;
    const nextTop: f32 = this.clampScrollTop(this.scrollTopVal + stepPx);
    if (nextTop !== this.scrollTopVal) {
      this.scrollTopVal = nextTop;
      this.container.setScroll(nextTop, 0.0);
      this.renderWindow(false);
    }
  }

  handleKeyDown(key: string): bool {
    const n: i32 = toI32(this.items.length);
    if (n <= 0) {
      return false;
    }

    const pageStep: i32 = toI32(ceilDivU32(this.viewportHeightVal, this.estimatedRowHeight()));
    let next: i32 = this.focusedIndex >= 0 ? this.focusedIndex : toI32(this.visibleStart);

    if (key === "ArrowDown") {
      next = next + 1;
    } else if (key === "ArrowUp") {
      next = next - 1;
    } else if (key === "PageDown") {
      next = next + (pageStep > 1 ? pageStep : 1);
    } else if (key === "PageUp") {
      next = next - (pageStep > 1 ? pageStep : 1);
    } else if (key === "Home") {
      next = 0;
    } else if (key === "End") {
      next = n - 1;
    } else {
      return false;
    }

    if (next < 0) {
      next = 0;
    }
    if (next >= n) {
      next = n - 1;
    }

    this.focusedIndex = next;
    const itemTop: f32 = this.getItemOffset(toU32(next));
    const itemBottom: f32 = itemTop + this.getItemHeight(toU32(next));

    if (itemTop < this.scrollTopVal) {
      const targetTop: f32 = this.clampScrollTop(itemTop);
      this.scrollTopVal = targetTop;
      this.container.setScroll(targetTop, 0.0);
    } else if (itemBottom > this.scrollTopVal + this.viewportHeightVal) {
      const targetTop: f32 = this.clampScrollTop(itemBottom - this.viewportHeightVal);
      this.scrollTopVal = targetTop;
      this.container.setScroll(targetTop, 0.0);
    }

    this.renderWindow(true);
    return true;
  }

  dispose(): void {
    const uw = this.unsubWheel;
    if (uw !== null) {
      uw();
      this.unsubWheel = null;
    }
    const us = this.unsubScroll;
    if (us !== null) {
      us();
      this.unsubScroll = null;
    }
    const uk = this.unsubKeyDown;
    if (uk !== null) {
      uk();
      this.unsubKeyDown = null;
    }
    const poolLen: u32 = toU32(this.pool.length);
    for (let i: u32 = 0; i < poolLen; i = i + 1) {
      this.pool[i].remove();
    }
    this.pool = [];
    this.slotBoundItem = [];
    this.slotBoundY = [];
    this.slotVisible = [];
    this.spacer.remove();
  }
}
