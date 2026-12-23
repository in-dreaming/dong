// SPDX-License-Identifier: MIT
// Complete SceneGraph API backed directly by `dong_scene_*` C ABI.

import {
  DONG_SCENE_KIND_BOX,
  DONG_SCENE_KIND_IMAGE,
  DONG_SCENE_KIND_TEXT,
  DONG_SCENE_PROP_BACKGROUND_COLOR,
  DONG_SCENE_PROP_BORDER_BOTTOM_COLOR,
  DONG_SCENE_PROP_BORDER_BOTTOM_WIDTH,
  DONG_SCENE_PROP_BORDER_COLOR,
  DONG_SCENE_PROP_BORDER_LEFT_COLOR,
  DONG_SCENE_PROP_BORDER_LEFT_WIDTH,
  DONG_SCENE_PROP_BORDER_RADIUS,
  DONG_SCENE_PROP_BORDER_RIGHT_COLOR,
  DONG_SCENE_PROP_BORDER_RIGHT_WIDTH,
  DONG_SCENE_PROP_BORDER_TOP_COLOR,
  DONG_SCENE_PROP_BORDER_TOP_WIDTH,
  DONG_SCENE_PROP_BORDER_WIDTH,
  DONG_SCENE_PROP_FONT_FAMILY,
  DONG_SCENE_PROP_FONT_SIZE,
  DONG_SCENE_PROP_FONT_WEIGHT,
  DONG_SCENE_PROP_HEIGHT,
  DONG_SCENE_PROP_IMAGE_SRC,
  DONG_SCENE_PROP_LINE_HEIGHT,
  DONG_SCENE_PROP_NAME,
  DONG_SCENE_PROP_OPACITY,
  DONG_SCENE_PROP_ROTATION,
  DONG_SCENE_PROP_TEXT,
  DONG_SCENE_PROP_TEXT_ALIGN,
  DONG_SCENE_PROP_TEXT_COLOR,
  DONG_SCENE_PROP_VISIBLE,
  DONG_SCENE_PROP_WIDTH,
  DONG_SCENE_PROP_X,
  DONG_SCENE_PROP_Y,
  DONG_SCENE_PROP_Z_ORDER,
  hostDefaultViewId,
  hostFlushCmds,
  hostSceneAdd,
  hostSceneClear,
  hostSceneFind,
  hostSceneRemove,
  hostSceneSetBool,
  hostSceneSetColor,
  hostSceneSetF32,
  hostSceneSetText,
} from "./host";

export class SceneNode {
  readonly viewId: u32;
  readonly sceneId: u32;

  constructor(viewId: u32, sceneId: u32) {
    this.viewId = viewId;
    this.sceneId = sceneId;
  }

  setPosition(x: f32, y: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_X, x);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_Y, y);
    return this;
  }

  setSize(width: f32, height: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_WIDTH, width);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_HEIGHT, height);
    return this;
  }

  setTransform(
    x: f32,
    y: f32,
    width: f32,
    height: f32,
    rot: f32,
    opacity: f32,
  ): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_X, x);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_Y, y);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_WIDTH, width);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_HEIGHT, height);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_ROTATION, rot);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_OPACITY, opacity);
    return this;
  }

  setTransformVec(pos: Vec2f, size: Vec2f, rot: f32, opacity: f32): SceneNode {
    return this.setTransform(pos.x, pos.y, size.x, size.y, rot, opacity);
  }

  setZOrder(z: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_Z_ORDER, z);
    return this;
  }

  setRotation(radians: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_ROTATION, radians);
    return this;
  }

  setOpacity(opacity: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_OPACITY, opacity);
    return this;
  }

  setColor(rgba: u32): SceneNode {
    hostSceneSetColor(this.viewId, this.sceneId, DONG_SCENE_PROP_BACKGROUND_COLOR, rgba);
    return this;
  }

  setBackgroundColor(rgba: u32): SceneNode {
    hostSceneSetColor(this.viewId, this.sceneId, DONG_SCENE_PROP_BACKGROUND_COLOR, rgba);
    return this;
  }

  setBorderWidth(width: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_WIDTH, width);
    return this;
  }

  setBorderWidths(top: f32, right: f32, bottom: f32, left: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_TOP_WIDTH, top);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_RIGHT_WIDTH, right);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_BOTTOM_WIDTH, bottom);
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_LEFT_WIDTH, left);
    return this;
  }

  setBorderRadius(radius: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_RADIUS, radius);
    return this;
  }

  setBorderColor(rgba: u32): SceneNode {
    hostSceneSetColor(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_COLOR, rgba);
    return this;
  }

  setBorderColors(top: u32, right: u32, bottom: u32, left: u32): SceneNode {
    hostSceneSetColor(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_TOP_COLOR, top);
    hostSceneSetColor(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_RIGHT_COLOR, right);
    hostSceneSetColor(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_BOTTOM_COLOR, bottom);
    hostSceneSetColor(this.viewId, this.sceneId, DONG_SCENE_PROP_BORDER_LEFT_COLOR, left);
    return this;
  }

  setText(text: string): SceneNode {
    hostSceneSetText(this.viewId, this.sceneId, DONG_SCENE_PROP_TEXT, text);
    return this;
  }

  setTextColor(rgba: u32): SceneNode {
    hostSceneSetColor(this.viewId, this.sceneId, DONG_SCENE_PROP_TEXT_COLOR, rgba);
    return this;
  }

  setFontSize(sizePx: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_FONT_SIZE, sizePx);
    return this;
  }

  setLineHeight(lineHeight: f32): SceneNode {
    hostSceneSetF32(this.viewId, this.sceneId, DONG_SCENE_PROP_LINE_HEIGHT, lineHeight);
    return this;
  }

  setFontFamily(family: string): SceneNode {
    hostSceneSetText(this.viewId, this.sceneId, DONG_SCENE_PROP_FONT_FAMILY, family);
    return this;
  }

  setFontWeight(weight: string): SceneNode {
    hostSceneSetText(this.viewId, this.sceneId, DONG_SCENE_PROP_FONT_WEIGHT, weight);
    return this;
  }

  setTextAlign(align: string): SceneNode {
    hostSceneSetText(this.viewId, this.sceneId, DONG_SCENE_PROP_TEXT_ALIGN, align);
    return this;
  }

  setImageSrc(src: string): SceneNode {
    hostSceneSetText(this.viewId, this.sceneId, DONG_SCENE_PROP_IMAGE_SRC, src);
    return this;
  }

  setName(name: string): SceneNode {
    hostSceneSetText(this.viewId, this.sceneId, DONG_SCENE_PROP_NAME, name);
    return this;
  }

  setVisible(visible: bool): SceneNode {
    hostSceneSetBool(this.viewId, this.sceneId, DONG_SCENE_PROP_VISIBLE, visible);
    return this;
  }

  remove(): void {
    hostSceneRemove(this.viewId, this.sceneId);
  }
}

export class SceneGraph {
  readonly viewId: u32;

  constructor(viewId: u32) {
    this.viewId = viewId;
  }

  addBox(parentId: u32, name: string): SceneNode {
    const id: u32 = hostSceneAdd(this.viewId, DONG_SCENE_KIND_BOX, parentId, name);
    return new SceneNode(this.viewId, id);
  }

  addText(parentId: u32, name: string, text: string = ""): SceneNode {
    const id: u32 = hostSceneAdd(this.viewId, DONG_SCENE_KIND_TEXT, parentId, name);
    const node = new SceneNode(this.viewId, id);
    if (text.length > 0) {
      node.setText(text);
    }
    return node;
  }

  addImage(parentId: u32, name: string, src: string = ""): SceneNode {
    const id: u32 = hostSceneAdd(this.viewId, DONG_SCENE_KIND_IMAGE, parentId, name);
    const node = new SceneNode(this.viewId, id);
    if (src.length > 0) {
      node.setImageSrc(src);
    }
    return node;
  }

  findByName(name: string): SceneNode | null {
    const id: u32 = hostSceneFind(this.viewId, name);
    return id !== 0 ? new SceneNode(this.viewId, id) : null;
  }

  clear(): void {
    hostSceneClear(this.viewId);
  }

  flush(): void {
    hostFlushCmds();
  }
}

export function getSceneGraph(): SceneGraph {
  return new SceneGraph(hostDefaultViewId());
}
