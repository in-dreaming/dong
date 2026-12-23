// SPDX-License-Identifier: MIT
// Strong-typed DOM Document & Element wrappers over u64 nodeId handles.

import {
  DONG_BOOL_PROP_CHECKED,
  DONG_BOOL_PROP_CLASS_CONTAINS,
  DONG_BOOL_PROP_DIALOG_OPEN,
  DONG_BOOL_PROP_DISABLED,
  DONG_BOOL_PROP_HAS_ATTR,
  DONG_BOOL_PROP_MATCHES,
  DONG_BOOL_STATE_CHECKED,
  DONG_BOOL_STATE_DISABLED,
  DONG_DOM_ACTION_BLUR,
  DONG_DOM_ACTION_CLICK,
  DONG_DOM_ACTION_DIALOG_CLOSE,
  DONG_DOM_ACTION_DIALOG_SHOW,
  DONG_DOM_ACTION_DIALOG_SHOW_MODAL,
  DONG_DOM_ACTION_FOCUS,
  DONG_METRIC_CLIENT_HEIGHT,
  DONG_METRIC_CLIENT_WIDTH,
  DONG_METRIC_OFFSET_HEIGHT,
  DONG_METRIC_OFFSET_LEFT,
  DONG_METRIC_OFFSET_TOP,
  DONG_METRIC_OFFSET_WIDTH,
  DONG_METRIC_RECT_H,
  DONG_METRIC_RECT_W,
  DONG_METRIC_RECT_X,
  DONG_METRIC_RECT_Y,
  DONG_METRIC_SCROLL_HEIGHT,
  DONG_METRIC_SCROLL_LEFT,
  DONG_METRIC_SCROLL_TOP,
  DONG_METRIC_SCROLL_WIDTH,
  DONG_STR_PROP_ATTR,
  DONG_STR_PROP_CLASS_NAME,
  DONG_STR_PROP_COMPUTED_STYLE,
  DONG_STR_PROP_DIALOG_RETURN_VALUE,
  DONG_STR_PROP_ID,
  DONG_STR_PROP_STYLE,
  DONG_STR_PROP_TAG_NAME,
  DONG_STR_PROP_TEXT_CONTENT,
  DONG_STR_PROP_VALUE,
  cmdDomAction,
  cmdDomAppend,
  cmdDomClassAdd,
  cmdDomClassRemove,
  cmdDomClassToggle,
  cmdDomClearChildren,
  cmdDomInsertBefore,
  cmdDomRemove,
  cmdDomRemoveAttr,
  cmdDomScroll,
  cmdDomSetAttr,
  cmdDomSetBool,
  cmdDomSetInnerHTML,
  cmdDomSetStyle,
  cmdDomSetStyleAuto,
  cmdDomSetStyleColor,
  cmdDomSetStyleEnum,
  cmdDomSetStyleF32,
  cmdDomSetStyleI32,
  cmdDomSetStylePercent,
  cmdDomSetStylePx,
  cmdDomSetText,
  cmdDomSetValue,
  cmdDomUnsetStyle,
  hostClearCmds,
  hostCloneNode,
  hostCreateElement,
  hostCreateTextNode,
  hostDefaultViewId,
  hostEnsureCmdBuffer,
  hostFlushCmds,
  hostGetBoolProp,
  hostGetById,
  hostGetFirstChild,
  hostGetMetric,
  hostGetNextSibling,
  hostGetParent,
  hostGetStrProp,
  hostGetView,
  hostMeasureText,
  hostQuerySelector,
  hostQuerySelectorAll,
} from "./host";
import {
  FetchHandler,
  RafHandler,
  TimerHandler,
  UiEventHandler,
  addEventListenerForNode,
  cancelRaf,
  cancelTimer,
  scheduleRaf,
  scheduleTimer,
  setViewFrameHandler,
  startFetchRequest,
} from "./events";

export class DomRect {
  readonly x: f64;
  readonly y: f64;
  readonly width: f64;
  readonly height: f64;

  constructor(x: f64, y: f64, width: f64, height: f64) {
    this.x = x;
    this.y = y;
    this.width = width;
    this.height = height;
  }
}

export class Element {
  readonly viewId: u32;
  readonly nodeId: u64;

  constructor(viewId: u32, nodeId: u64) {
    this.viewId = viewId;
    this.nodeId = nodeId;
  }

  // --- Batched DongDomMutation Write Operations ---

  setText(text: string): Element {
    cmdDomSetText(this.viewId, this.nodeId, text);
    return this;
  }

  setValue(value: string): Element {
    cmdDomSetValue(this.viewId, this.nodeId, value);
    return this;
  }

  setStyle(prop: string, value: string): Element {
    cmdDomSetStyle(this.viewId, this.nodeId, prop, value);
    return this;
  }

  setStylePx(propId: u16, px: f32): Element {
    cmdDomSetStylePx(this.viewId, this.nodeId, propId, px);
    return this;
  }

  setStylePercent(propId: u16, pct: f32): Element {
    cmdDomSetStylePercent(this.viewId, this.nodeId, propId, pct);
    return this;
  }

  setStyleF32(propId: u16, val: f32): Element {
    cmdDomSetStyleF32(this.viewId, this.nodeId, propId, val);
    return this;
  }

  setStyleI32(propId: u16, val: i32): Element {
    cmdDomSetStyleI32(this.viewId, this.nodeId, propId, val);
    return this;
  }

  setStyleColor(propId: u16, rgba8: u32): Element {
    cmdDomSetStyleColor(this.viewId, this.nodeId, propId, rgba8);
    return this;
  }

  setStyleEnum(propId: u16, enumVal: u16): Element {
    cmdDomSetStyleEnum(this.viewId, this.nodeId, propId, enumVal);
    return this;
  }

  setStyleAuto(propId: u16): Element {
    cmdDomSetStyleAuto(this.viewId, this.nodeId, propId);
    return this;
  }

  unsetStyle(propId: u16): Element {
    cmdDomUnsetStyle(this.viewId, this.nodeId, propId);
    return this;
  }

  setAttr(name: string, value: string): Element {
    cmdDomSetAttr(this.viewId, this.nodeId, name, value);
    return this;
  }

  removeAttr(name: string): Element {
    cmdDomRemoveAttr(this.viewId, this.nodeId, name);
    return this;
  }

  addClass(cls: string): Element {
    cmdDomClassAdd(this.viewId, this.nodeId, cls);
    return this;
  }

  removeClass(cls: string): Element {
    cmdDomClassRemove(this.viewId, this.nodeId, cls);
    return this;
  }

  toggleClass(cls: string): Element {
    cmdDomClassToggle(this.viewId, this.nodeId, cls);
    return this;
  }

  setChecked(checked: bool): Element {
    cmdDomSetBool(this.viewId, this.nodeId, DONG_BOOL_STATE_CHECKED, checked);
    return this;
  }

  setDisabled(disabled: bool): Element {
    cmdDomSetBool(this.viewId, this.nodeId, DONG_BOOL_STATE_DISABLED, disabled);
    return this;
  }

  setInnerHTML(html: string): Element {
    cmdDomSetInnerHTML(this.viewId, this.nodeId, html);
    return this;
  }

  appendChild(child: Element): Element {
    cmdDomAppend(this.viewId, this.nodeId, child.nodeId);
    return this;
  }

  insertBefore(newChild: Element, refChild: Element | null): Element {
    const refId: u64 = refChild !== null ? refChild.nodeId : 0;
    cmdDomInsertBefore(this.viewId, this.nodeId, newChild.nodeId, refId);
    return this;
  }

  clearChildren(): Element {
    cmdDomClearChildren(this.viewId, this.nodeId);
    return this;
  }

  remove(): void {
    cmdDomRemove(this.viewId, this.nodeId);
  }

  setScroll(scrollTop: f32, scrollLeft: f32): Element {
    cmdDomScroll(this.viewId, this.nodeId, scrollTop, scrollLeft);
    return this;
  }

  focus(): void {
    cmdDomAction(this.viewId, this.nodeId, DONG_DOM_ACTION_FOCUS);
  }

  blur(): void {
    cmdDomAction(this.viewId, this.nodeId, DONG_DOM_ACTION_BLUR);
  }

  click(): void {
    cmdDomAction(this.viewId, this.nodeId, DONG_DOM_ACTION_CLICK);
  }

  showDialog(): void {
    cmdDomAction(this.viewId, this.nodeId, DONG_DOM_ACTION_DIALOG_SHOW);
  }

  showModal(): void {
    cmdDomAction(this.viewId, this.nodeId, DONG_DOM_ACTION_DIALOG_SHOW_MODAL);
  }

  closeDialog(): void {
    cmdDomAction(this.viewId, this.nodeId, DONG_DOM_ACTION_DIALOG_CLOSE);
  }

  // --- Tree Traversal Operations ---

  parent(): Element | null {
    const id: u64 = hostGetParent(this.viewId, this.nodeId);
    return id !== 0 ? new Element(this.viewId, id) : null;
  }

  firstChild(): Element | null {
    const id: u64 = hostGetFirstChild(this.viewId, this.nodeId);
    return id !== 0 ? new Element(this.viewId, id) : null;
  }

  nextSibling(): Element | null {
    const id: u64 = hostGetNextSibling(this.viewId, this.nodeId);
    return id !== 0 ? new Element(this.viewId, id) : null;
  }

  children(): Element[] {
    const out: Element[] = [];
    let cur: u64 = hostGetFirstChild(this.viewId, this.nodeId);
    while (cur !== 0) {
      out.push(new Element(this.viewId, cur));
      cur = hostGetNextSibling(this.viewId, cur);
    }
    return out;
  }

  // --- Synchronous Read Operations ---

  getText(): string {
    return hostGetStrProp(this.viewId, this.nodeId, DONG_STR_PROP_TEXT_CONTENT, "");
  }

  getValue(): string {
    return hostGetStrProp(this.viewId, this.nodeId, DONG_STR_PROP_VALUE, "");
  }

  getAttr(name: string): string {
    return hostGetStrProp(this.viewId, this.nodeId, DONG_STR_PROP_ATTR, name);
  }

  getStyle(prop: string): string {
    return hostGetStrProp(this.viewId, this.nodeId, DONG_STR_PROP_STYLE, prop);
  }

  getComputedStyle(prop: string): string {
    return hostGetStrProp(this.viewId, this.nodeId, DONG_STR_PROP_COMPUTED_STYLE, prop);
  }

  tagName(): string {
    return hostGetStrProp(this.viewId, this.nodeId, DONG_STR_PROP_TAG_NAME, "");
  }

  id(): string {
    return hostGetStrProp(this.viewId, this.nodeId, DONG_STR_PROP_ID, "");
  }

  className(): string {
    return hostGetStrProp(this.viewId, this.nodeId, DONG_STR_PROP_CLASS_NAME, "");
  }

  dialogReturnValue(): string {
    return hostGetStrProp(this.viewId, this.nodeId, DONG_STR_PROP_DIALOG_RETURN_VALUE, "");
  }

  isChecked(): bool {
    return hostGetBoolProp(this.viewId, this.nodeId, DONG_BOOL_PROP_CHECKED, "");
  }

  isDisabled(): bool {
    return hostGetBoolProp(this.viewId, this.nodeId, DONG_BOOL_PROP_DISABLED, "");
  }

  hasClass(cls: string): bool {
    return hostGetBoolProp(this.viewId, this.nodeId, DONG_BOOL_PROP_CLASS_CONTAINS, cls);
  }

  matches(selector: string): bool {
    return hostGetBoolProp(this.viewId, this.nodeId, DONG_BOOL_PROP_MATCHES, selector);
  }

  isDialogOpen(): bool {
    return hostGetBoolProp(this.viewId, this.nodeId, DONG_BOOL_PROP_DIALOG_OPEN, "");
  }

  hasAttr(name: string): bool {
    return hostGetBoolProp(this.viewId, this.nodeId, DONG_BOOL_PROP_HAS_ATTR, name);
  }

  getMetric(metricId: u32): f64 {
    return hostGetMetric(this.viewId, this.nodeId, metricId);
  }

  offsetWidth(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_OFFSET_WIDTH);
  }

  offsetHeight(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_OFFSET_HEIGHT);
  }

  offsetTop(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_OFFSET_TOP);
  }

  offsetLeft(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_OFFSET_LEFT);
  }

  clientWidth(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_CLIENT_WIDTH);
  }

  clientHeight(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_CLIENT_HEIGHT);
  }

  scrollWidth(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_SCROLL_WIDTH);
  }

  scrollHeight(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_SCROLL_HEIGHT);
  }

  scrollTop(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_SCROLL_TOP);
  }

  scrollLeft(): f64 {
    return hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_SCROLL_LEFT);
  }

  getRect(): DomRect {
    return new DomRect(
      hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_RECT_X),
      hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_RECT_Y),
      hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_RECT_W),
      hostGetMetric(this.viewId, this.nodeId, DONG_METRIC_RECT_H),
    );
  }

  query(selector: string): Element | null {
    const id: u64 = hostQuerySelector(this.viewId, this.nodeId, selector);
    return id !== 0 ? new Element(this.viewId, id) : null;
  }

  queryAll(selector: string): Element[] {
    const ids: u64[] = hostQuerySelectorAll(this.viewId, this.nodeId, selector);
    const result: Element[] = [];
    const len: u32 = toU32(ids.length);
    for (let i: u32 = 0; i < len; i = i + 1) {
      result.push(new Element(this.viewId, ids[i]));
    }
    return result;
  }

  clone(deep: bool): Element {
    const id: u64 = hostCloneNode(this.viewId, this.nodeId, deep);
    return new Element(this.viewId, id);
  }

  // --- Closure Event Registration ---

  on(eventType: string, handler: UiEventHandler, capture: bool = false): () => void {
    return addEventListenerForNode(this.viewId, this.nodeId, eventType, handler, capture);
  }

  onCapture(eventType: string, handler: UiEventHandler): () => void {
    return addEventListenerForNode(this.viewId, this.nodeId, eventType, handler, true);
  }
}

export class Document {
  readonly viewId: u32;

  constructor(viewId: u32) {
    this.viewId = viewId;
  }

  getById(id: string): Element | null {
    const nodeId: u64 = hostGetById(this.viewId, id);
    return nodeId !== 0 ? new Element(this.viewId, nodeId) : null;
  }

  mustById(id: string): Element {
    const nodeId: u64 = hostGetById(this.viewId, id);
    if (nodeId === 0) {
      throw new Error("Element not found: #" + id);
    }
    return new Element(this.viewId, nodeId);
  }

  query(selector: string): Element | null {
    const nodeId: u64 = hostQuerySelector(this.viewId, 0, selector);
    return nodeId !== 0 ? new Element(this.viewId, nodeId) : null;
  }

  queryAll(selector: string): Element[] {
    const ids: u64[] = hostQuerySelectorAll(this.viewId, 0, selector);
    const result: Element[] = [];
    const len: u32 = toU32(ids.length);
    for (let i: u32 = 0; i < len; i = i + 1) {
      result.push(new Element(this.viewId, ids[i]));
    }
    return result;
  }

  createElement(tag: string): Element {
    return new Element(this.viewId, hostCreateElement(this.viewId, tag));
  }

  createTextNode(text: string): Element {
    return new Element(this.viewId, hostCreateTextNode(this.viewId, text));
  }

  on(eventType: string, handler: UiEventHandler, capture: bool = false): () => void {
    return addEventListenerForNode(this.viewId, 0, eventType, handler, capture);
  }

  setTimeout(handler: TimerHandler, delayMs: f64): u32 {
    return scheduleTimer(this.viewId, handler, delayMs, false);
  }

  clearTimeout(timerId: u32): void {
    cancelTimer(this.viewId, timerId);
  }

  setInterval(handler: TimerHandler, delayMs: f64): u32 {
    return scheduleTimer(this.viewId, handler, delayMs, true);
  }

  clearInterval(timerId: u32): void {
    cancelTimer(this.viewId, timerId);
  }

  requestAnimationFrame(handler: RafHandler): u32 {
    return scheduleRaf(this.viewId, handler);
  }

  cancelAnimationFrame(rafId: u32): void {
    cancelRaf(this.viewId, rafId);
  }

  onFrame(handler: (dtMs: f32) => void): void {
    setViewFrameHandler(this.viewId, (_vid: u32, dtMs: f32): void => {
      handler(dtMs);
    });
  }

  clearFrameHandler(): void {
    setViewFrameHandler(this.viewId, null);
  }

  measureText(text: string, fontSize: f32, maxWidth: f32): Vec2f {
    return hostMeasureText(this.viewId, text, fontSize, maxWidth);
  }

  fetch(url: string, handler: FetchHandler): u32 {
    return startFetchRequest(this.viewId, url, handler);
  }

  flush(): void {
    hostFlushCmds();
  }
}

export function getDocument(): Document {
  hostEnsureCmdBuffer(1024);
  return new Document(hostDefaultViewId());
}

export function getView(name: string): Document | null {
  const vid: u32 = hostGetView(name);
  if (vid === 0) {
    return null;
  }
  return new Document(vid);
}

export function registerApp(setup: (doc: Document) => void): void {
  hostEnsureCmdBuffer(1024);
  const doc = new Document(hostDefaultViewId());
  try {
    setup(doc);
    hostFlushCmds();
  } catch (err: unknown) {
    hostClearCmds();
    throw err;
  }
}
