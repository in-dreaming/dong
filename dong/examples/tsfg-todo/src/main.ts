// SPDX-License-Identifier: MIT
// Flagship Example 2: Todo Application using @dong/ui Components, Signals & Closures.

import {
  Document,
  Element,
  Signal,
  UiEvent,
  hostFlushCmds,
  registerApp,
} from "@dong/ui";

class TodoItem {
  id: i32;
  text: string;
  done: bool;

  constructor(id: i32, text: string, done: bool) {
    this.id = id;
    this.text = text;
    this.done = done;
  }
}

const FILTER_ALL: i32 = 0;
const FILTER_ACTIVE: i32 = 1;
const FILTER_DONE: i32 = 2;

let gDoc: Document | null = null;
let gTodos: TodoItem[] = [];
let gNextId: i32 = 1;
let gFilter: Signal<i32> | null = null;
let gRenderedRows: Element[] = [];
let gRowUnsubs: (() => void)[] = [];
let gInputText: string = "";

function clearRenderedRows(): void {
  const unsubLen: u32 = toU32(gRowUnsubs.length);
  for (let i: u32 = 0; i < unsubLen; i = i + 1) {
    gRowUnsubs[i]();
  }
  gRowUnsubs = [];

  const rowLen: u32 = toU32(gRenderedRows.length);
  for (let i: u32 = 0; i < rowLen; i = i + 1) {
    gRenderedRows[i].remove();
  }
  gRenderedRows = [];
}

function toggleTodoInternal(itemId: i32): i32 {
  const len: u32 = toU32(gTodos.length);
  for (let i: u32 = 0; i < len; i = i + 1) {
    if (gTodos[i].id === itemId) {
      gTodos[i].done = !gTodos[i].done;
      break;
    }
  }
  renderTodoList();
  return countDone();
}

function deleteTodoInternal(itemId: i32): void {
  const next: TodoItem[] = [];
  const len: u32 = toU32(gTodos.length);
  for (let i: u32 = 0; i < len; i = i + 1) {
    if (gTodos[i].id !== itemId) {
      next.push(gTodos[i]);
    }
  }
  gTodos = next;
  renderTodoList();
}

function addTodoInternal(rawText: string): i32 {
  const trimmed: string = rawText.trim();
  if (trimmed.length === 0) {
    return toI32(gTodos.length);
  }
  gTodos.push(new TodoItem(gNextId, trimmed, false));
  gNextId = gNextId + 1;
  gInputText = "";
  const doc = gDoc;
  if (doc !== null) {
    const inputEl = doc.getById("todo-input");
    if (inputEl !== null) {
      inputEl.setValue("");
    }
  }
  renderTodoList();
  return toI32(gTodos.length);
}

function clearDoneInternal(): void {
  const next: TodoItem[] = [];
  const len: u32 = toU32(gTodos.length);
  for (let i: u32 = 0; i < len; i = i + 1) {
    if (!gTodos[i].done) {
      next.push(gTodos[i]);
    }
  }
  gTodos = next;
  renderTodoList();
}

function countDone(): i32 {
  let doneCount: i32 = 0;
  const len: u32 = toU32(gTodos.length);
  for (let i: u32 = 0; i < len; i = i + 1) {
    if (gTodos[i].done) {
      doneCount = doneCount + 1;
    }
  }
  return doneCount;
}

function renderTodoList(): i32 {
  const doc = gDoc;
  const filterSig = gFilter;
  if (doc === null || filterSig === null) {
    return 0;
  }

  const filterMode: i32 = filterSig.get();
  const listRoot = doc.mustById("todo-list");
  clearRenderedRows();

  const total: i32 = toI32(gTodos.length);
  const doneCount: i32 = countDone();
  const activeCount: i32 = total - doneCount;

  const btnAll = doc.mustById("filter-all");
  const btnActive = doc.mustById("filter-active");
  const btnDone = doc.mustById("filter-done");
  btnAll.setText(`All (${total})`);
  btnActive.setText(`Active (${activeCount})`);
  btnDone.setText(`Done (${doneCount})`);

  if (filterMode === FILTER_ALL) btnAll.addClass("active");
  else btnAll.removeClass("active");
  if (filterMode === FILTER_ACTIVE) btnActive.addClass("active");
  else btnActive.removeClass("active");
  if (filterMode === FILTER_DONE) btnDone.addClass("active");
  else btnDone.removeClass("active");

  const summary = doc.mustById("todo-summary");
  summary.setText(activeCount === 1 ? "1 item left" : `${activeCount} items left`);

  let visible: i32 = 0;
  const len: u32 = toU32(gTodos.length);
  for (let i: u32 = 0; i < len; i = i + 1) {
    const item: TodoItem = gTodos[i];
    if (filterMode === FILTER_ACTIVE && item.done) continue;
    if (filterMode === FILTER_DONE && !item.done) continue;

    const itemId: i32 = item.id;
    const row = doc.createElement("div");
    row.addClass("todo-item");

    const check = doc.createElement("div");
    check.addClass("todo-check");
    if (item.done) {
      check.addClass("done");
      check.setText("V");
    }
    const unsubToggle = check.on("click", (_ev: UiEvent): void => {
      toggleTodoInternal(itemId);
    });
    gRowUnsubs.push(unsubToggle);

    const textEl = doc.createElement("span");
    textEl.addClass("todo-text");
    if (item.done) {
      textEl.addClass("done");
    }
    textEl.setText(item.text);

    const delBtn = doc.createElement("button");
    delBtn.addClass("todo-del");
    delBtn.setText("X");
    const unsubDel = delBtn.on("click", (_ev: UiEvent): void => {
      deleteTodoInternal(itemId);
    });
    gRowUnsubs.push(unsubDel);

    row.appendChild(check);
    row.appendChild(textEl);
    row.appendChild(delBtn);
    listRoot.appendChild(row);
    gRenderedRows.push(row);
    visible = visible + 1;
  }

  return visible;
}

export function main(): i32 {
  gTodos = [
    new TodoItem(1, "Build @dong/ui standard package", true),
    new TodoItem(2, "Verify VM and AOT pixel parity", true),
    new TodoItem(3, "Add zero-GC Direct Draw HUD", false),
    new TodoItem(4, "Ship tsfg script engine", false),
  ];
  gNextId = 5;

  registerApp((doc: Document): void => {
    gDoc = doc;
    const filter = new Signal<i32>(FILTER_ALL);
    gFilter = filter;

    filter.subscribe((_mode: i32): void => {
      renderTodoList();
    });

    const inputEl = doc.mustById("todo-input");
    inputEl.on("input", (_ev: UiEvent): void => {
      gInputText = inputEl.getValue();
    });
    inputEl.on("keydown", (ev: UiEvent): void => {
      if (ev.key === "Enter" || ev.keyCode === 13) {
        addTodoInternal(inputEl.getValue());
      }
    });

    doc.mustById("btn-add").on("click", (_ev: UiEvent): void => {
      const currentVal: string = inputEl.getValue();
      addTodoInternal(currentVal.length > 0 ? currentVal : gInputText);
    });

    doc.mustById("filter-all").on("click", (_ev: UiEvent): void => {
      filter.set(FILTER_ALL);
    });
    doc.mustById("filter-active").on("click", (_ev: UiEvent): void => {
      filter.set(FILTER_ACTIVE);
    });
    doc.mustById("filter-done").on("click", (_ev: UiEvent): void => {
      filter.set(FILTER_DONE);
    });
    doc.mustById("btn-clear-done").on("click", (_ev: UiEvent): void => {
      clearDoneInternal();
    });
  });

  return toI32(gTodos.length);
}

export function addDemoTodo(): i32 {
  const count: i32 = addTodoInternal("Verify tsfg hot reload");
  hostFlushCmds();
  return count;
}

export function toggleTodoById(id: i32): i32 {
  const done: i32 = toggleTodoInternal(id);
  hostFlushCmds();
  return done;
}

export function setFilterMode(mode: i32): i32 {
  const sig = gFilter;
  if (sig === null) {
    return 0;
  }
  if (sig.get() === mode) {
    return toI32(gRenderedRows.length);
  }
  sig.set(mode);
  hostFlushCmds();
  return toI32(gRenderedRows.length);
}
