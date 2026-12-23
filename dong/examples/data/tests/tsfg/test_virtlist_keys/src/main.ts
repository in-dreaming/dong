// SPDX-License-Identifier: MIT
// Regression test: VirtualList PageUp / PageDown keyboard navigation via DongUiEvent.

import {
  Document,
  Element,
  VirtualList,
  VirtualListConfig,
  registerApp,
} from "@dong/ui";

let gList: VirtualList<string> | null = null;

export function main(): i32 {
  registerApp((doc: Document): void => {
    const container = doc.mustById("list");
    const cfg = new VirtualListConfig<string>(
      container,
      30.0,
      1,
      (_slot: u32): Element => {
        const el = doc.createElement("div");
        el.setStyle("height", "30px");
        return el;
      },
      (rowEl: Element, item: string, _idx: u32): void => {
        rowEl.setText(item);
      },
    );
    cfg.viewportHeight = 150.0;
    const vl = new VirtualList<string>(cfg);
    const items: string[] = [];
    for (let i: i32 = 0; i < 100; i = i + 1) {
      items.push(`Row ${i}`);
    }
    vl.setItems(items);
    vl.setFocusedIndex(0);
    gList = vl;
  });
  return 1;
}

export function getFocusedIndex(): i32 {
  const vl = gList;
  return vl !== null ? vl.getFocusedIndex() : -1;
}

export function getScrollTopInt(): i32 {
  const vl = gList;
  return vl !== null ? toI32(vl.getScrollTop()) : -1;
}
