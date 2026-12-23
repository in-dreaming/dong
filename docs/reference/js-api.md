# 脚本 API 参考（`tsfg v1.0.0-rc.8` 与零封送 `dong_tsfg_abi.h`）

Dong v2 使用 **`tsfg v1.0.0-rc.8`** 静态 TypeScript 引擎作为唯一脚本运行时，全面迁移至零封送 C11/C++20 契约 **`include/dong_tsfg_abi.h`**（旧版序列化协议 `tsfg_cmd_protocol.h` 已彻底删除）与 **`include/dong_script_v2.h`**。

## 1. 零封送契约（`dong_tsfg_abi.h`）

- 契约版本：`DONG_TSFG_ABI_VERSION = 1u`
- 精确模式哈希：`DONG_TSFG_ABI_SCHEMA_HASH = 0x19099AE5896FD006`（启动时通过 `dong_tsfg_verify_abi` 强校验）

五大纯值/句柄契约族（无 GC 裸指针跨边界、无 C++ 异常）：

1. **DOM 树操作（`dong_dom_*`）**：基于代际句柄 `DongNodeHandle` 直接操作 `DOMArena`（`create_element`/`create_text`/`destroy_node`/`set_text`/`set_attr`/`append_child`/`insert_before`/`remove`/`clear_children`/`query_id*`）。
2. **强类型样式快路径（`dong_style_*`）**：绕过 CSS 字符串解析直接设置 `px`/`percent`/`f32`/`i32`/`color_rgba8`/`enum`/`auto`/`unset`/class atoms（复杂语法保留 `dong_style_set_raw_value` 逃生口）。
3. **32 B 批量 DOM 变更命令缓冲（`DongDomMutation` / `dong_dom_apply_mutations`）**：
   - `sizeof(DongDomMutation) == 32`（`op`、`prop_id`、`atom`、`target`、`node`、8 B `payload`），零指针、可重定位，配合 companion buffer 描述符 `DongDomMutationBatch`（64 位 `64 B` / 32 位 `32 B`：`mutations`、`string_data`、`atom_data`、`out_handles`）单次 FFI 跨界提交。
   - 支持临时句柄槽位（`DONG_NODE_HANDLE_TEMP_GEN`）在同一批次内引用新建节点。
   - 操作码覆盖树变更（1–15：`CREATE_ELEMENT` 至 `DOM_ACTION`）与强类型样式/滚动（16–29：`STYLE_SET_PX` 至 `SET_SCROLL`）。
4. **64 B 扁平事件流（`DongUiEvent` / `dong_event_*`）**：单缓存行记录，C++ 核心执行单遍 Capture → Target → Bubble 分发，键码使用平台无关 USB HID Page 0x07 Usage ID（`DongKeyCode`）。
5. **SceneGraph 与 DirectDraw（`dong_scene_*`、`dong_direct_draw_*`）**：`DongQuadInstance` 固定 `64 B`，零堆分配提交实例化四边形（`SOLID`/`ROUNDED`/`SHADOW`/`TEXTURED`/`ROUNDED4`/`SDF_GLYPH`）。

## 2. 脚本引擎公共 C API（`dong_script_v2.h`）

`DongScriptEngineV2` 支持四种执行等级 `DongScriptTierV2`：

- `DONG_SCRIPT_TIER_NONE` (0)
- `DONG_SCRIPT_TIER_VM` (1)：`.tbc` 字节码
- `DONG_SCRIPT_TIER_AOT_DYNAMIC` (2)：原生 `hot-dll` / `hot-so`
- `DONG_SCRIPT_TIER_AOT_STATIC` (3)：多模块静态合链 `.o`

关键函数清单：

| 函数 | 用途 |
|------|------|
| `dong_script_v2_create` / `destroy` | 创建/销毁脚本引擎实例（可经 `attach_view`/`detach_view` 共享至多视图） |
| `dong_script_v2_set_default_heap_quota` / `set_allocator` | 堆与 Arena 配额及自定义分配器 |
| `dong_script_v2_load_scripts_from_view` | 自动发现并加载 HTML `<script type="application/tsfg">` |
| `dong_script_v2_load_module` / `load_bytecode` | 加载文件模块或内存 `.tbc` 字节码 |
| `dong_script_v2_register_static_modules` / `load_static_module` | 注册与按 slug 加载静态 AOT `.o` 模块 |
| `dong_script_v2_get_module_count` / `get_loaded_tier` | 查询已加载模块数量与实际执行等级（用于强校验 VM vs `AOT_DYNAMIC` vs `AOT_STATIC`） |
| `dong_script_v2_call` | 调用导出函数（`I32`/`I64`/`U32`/`U64`/`F32`/`F64`/`BOOL`/`STRING`） |
| `dong_script_v2_tick` / `tick_view` | 驱动定时器、`requestAnimationFrame` 与帧回调 |
| `dong_script_v2_set_tpak_public_key` / `set_tpak_base_hash` / `mount_tpak` / `mount_tpak_file` / `rollback_tpak` / `get_tpak_status` | Ed25519 签名 `.tpak` 在线热补丁、版本校验与原子回滚 |
| `dong_script_v2_has_pending_hot_reload` / `commit_pending_hot_reload` / `discard_pending_hot_reload` | 帧末静默热重载提交与丢弃 |
| `dong_script_v2_get_gc_alloc_count` | 零 GC 热路径验证 |
| `dong_script_v2_get_last_trap` / `get_last_trap_info` / `get_last_error` / `clear_last_error` | 精确 Trap 与错误诊断读取及清除（避免粘滞错误） |
| `dong_script_v2_export_profile_json` | `DONG_PROFILER=1` 时导出 Chrome Trace JSON |

## 3. Per-Slot 模块隔离（`tsfg_module_slot.{hpp,cpp}`）

每个加载的 `tsfg` 模块拥有独立的 `TsfgModuleSlot`：

- 独立的重定向表绑定（`ensureModuleRedirectBound` / `active_redirect_owner_`），切换模块调用时自动激活归属槽位，防止跨模块 `.tpak` 补丁串扰。
- 独立的 Trap 状态与诊断记录（`recordModuleDiagnostics`、`slot.lastTrapCode()`），配合 `dong_script_v2_clear_last_error` 在下一轮执行前隔离历史错误。
- 支持通过 `ScopedActiveModule` 维护嵌套生命周期调用栈与捕获阶段事件路由。

## 4. 在 HTML 中声明与 `@dong/ui` 使用

```html
<script type="application/tsfg" src="counter.tbc" data-aot="counter.dll"></script>
```

设置环境变量 `DONG_TSFG_PREFER_AOT=1` 时优先加载对应平台的 AOT 动态库（`.dll` / `.so` / `.dylib`），未找到时回退至 `.tbc`。构建期加 `-Dtsfg=false` 会自动链接 `src/script/tsfg_script_stub_v2.cpp` 安全桩。

```ts
import { Document, Signal, UiEvent, registerApp } from "@dong/ui";

export function main(): i32 {
  registerApp((doc: Document): void => {
    const count = new Signal<i32>(0);
    const label = doc.mustById("count-label");
    count.subscribe((val: i32): void => {
      label.setText(`${val}`);
    });
    doc.mustById("btn-inc").on("click", (_ev: UiEvent): void => {
      count.set(count.get() + 1);
    });
  });
  return 0;
}
```

## 5. 测试验证（48 项）

`dong/examples/tsfg_unit_tests.cpp` 包含 **24 个测试函数**，在 VM（`.tbc`）与 `AOT_DYNAMIC` 双模式下各执行一次，合计 **48 项测试**：

```bash
cd dong
zig build run-tsfg-unit-tests -Dtsfg-aot=true -Doptimize=ReleaseFast
```

覆盖燃料/越界 Trap、异常隔离、零 GC DirectDraw、可重入点击与 Unicode、多视图共享、传播与子树移除、DomMetrics、Profiler Chrome Trace、Scratch 读写重置、AutoInit 一致性、命中测试与实时样式、RPG HUD `VirtualList`、DevTools Overlay、宿主事件与生命周期、混合等级与确定性数学、签名 `.tpak` 热补丁与回滚、宿主分配器与静默热重载、能力拒绝 Trap 与动态 AOT 检查、多模块隔离与捕获阶段、`.tpak` 生命周期回调、Flush 后粘滞 Trap、`LargeMutation`、虚拟列表翻页键以及 DevTools 实时样式编辑。

## 相关文档

- [渲染模式](../guide/render-modes.md)
- [CSS 子集](./css-subset.md)
- [Dong 扩展](./extensions.md)
- [环境变量](./env-vars.md)
