// SPDX-License-Identifier: MIT
// High-density Scene Graph API with zero-GC ByteWriter batch encoders.

import {
  CMD_SCENE_CLEAR,
  CMD_SCENE_REMOVE,
  CMD_SCENE_SET_COLOR,
  CMD_SCENE_SET_TRANSFORM,
  CMD_SCENE_SET_VISIBLE,
  DONG_SCENE_KIND_BOX,
  DONG_SCENE_KIND_IMAGE,
  DONG_SCENE_KIND_TEXT,
  cmdSceneClear,
  cmdSceneRemove,
  cmdSceneSetColor,
  cmdSceneSetTransform,
  cmdSceneSetVisible,
  hostDefaultViewId,
  hostFlushCmds,
  hostSceneAdd,
} from "./host";

@no_alloc
@no_gc
@no_host_io
export function sceneWriteTransform(
  w: ByteWriter,
  sceneId: u32,
  x: f32,
  y: f32,
  width: f32,
  height: f32,
  rot: f32,
  opacity: f32,
): void {
  w.writeU8(CMD_SCENE_SET_TRANSFORM);
  w.writeU32LE(sceneId);
  w.writeF32LE(x);
  w.writeF32LE(y);
  w.writeF32LE(width);
  w.writeF32LE(height);
  w.writeF32LE(rot);
  w.writeF32LE(opacity);
}

@no_alloc
@no_gc
@no_host_io
export function sceneWriteTransformVec(
  w: ByteWriter,
  sceneId: u32,
  pos: Vec2f,
  size: Vec2f,
  rot: f32,
  opacity: f32,
): void {
  sceneWriteTransform(w, sceneId, pos.x, pos.y, size.x, size.y, rot, opacity);
}

@no_alloc
@no_gc
@no_host_io
export function sceneWriteColor(w: ByteWriter, sceneId: u32, rgba: u32): void {
  w.writeU8(CMD_SCENE_SET_COLOR);
  w.writeU32LE(sceneId);
  w.writeU32LE(rgba);
}

@no_alloc
@no_gc
@no_host_io
export function sceneWriteRemove(w: ByteWriter, sceneId: u32): void {
  w.writeU8(CMD_SCENE_REMOVE);
  w.writeU32LE(sceneId);
}

@no_alloc
@no_gc
@no_host_io
export function sceneWriteClear(w: ByteWriter): void {
  w.writeU8(CMD_SCENE_CLEAR);
}

@no_alloc
@no_gc
@no_host_io
export function sceneWriteVisible(w: ByteWriter, sceneId: u32, visible: bool): void {
  w.writeU8(CMD_SCENE_SET_VISIBLE);
  w.writeU32LE(sceneId);
  w.writeU8(visible ? 1 : 0);
}

export class SceneNode {
  readonly viewId: u32;
  readonly sceneId: u32;

  constructor(viewId: u32, sceneId: u32) {
    this.viewId = viewId;
    this.sceneId = sceneId;
  }

  setTransform(
    x: f32,
    y: f32,
    width: f32,
    height: f32,
    rot: f32,
    opacity: f32,
  ): SceneNode {
    cmdSceneSetTransform(this.viewId, this.sceneId, x, y, width, height, rot, opacity);
    return this;
  }

  setTransformVec(pos: Vec2f, size: Vec2f, rot: f32, opacity: f32): SceneNode {
    cmdSceneSetTransform(
      this.viewId,
      this.sceneId,
      pos.x,
      pos.y,
      size.x,
      size.y,
      rot,
      opacity,
    );
    return this;
  }

  setColor(rgba: u32): SceneNode {
    cmdSceneSetColor(this.viewId, this.sceneId, rgba);
    return this;
  }

  setVisible(visible: bool): SceneNode {
    cmdSceneSetVisible(this.viewId, this.sceneId, visible);
    return this;
  }

  remove(): void {
    cmdSceneRemove(this.viewId, this.sceneId);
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

  addText(parentId: u32, name: string): SceneNode {
    const id: u32 = hostSceneAdd(this.viewId, DONG_SCENE_KIND_TEXT, parentId, name);
    return new SceneNode(this.viewId, id);
  }

  addImage(parentId: u32, name: string): SceneNode {
    const id: u32 = hostSceneAdd(this.viewId, DONG_SCENE_KIND_IMAGE, parentId, name);
    return new SceneNode(this.viewId, id);
  }

  clear(): void {
    cmdSceneClear(this.viewId);
  }

  flush(): void {
    hostFlushCmds();
  }
}

export function getSceneGraph(): SceneGraph {
  return new SceneGraph(hostDefaultViewId());
}
