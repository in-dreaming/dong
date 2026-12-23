# 第三方许可证

Dong 本体采用 [MIT License](../../LICENSE)。以下列出 Dong v2 构建与运行时直接使用的第三方依赖及其许可证。

| 依赖 | 用途 | 许可证 |
|------|------|--------|
| [HarfBuzz](https://harfbuzz.github.io/) (`third_party/harfbuzz`) | 文本整形（HarfBuzz-lean 子集，纯 Zig 构建） | Old MIT |
| [Taffy 0.17](https://github.com/DioxusLabs/taffy) (`deps/taffy_ffi`) | Flexbox / CSS Grid / Block 布局引擎（Rust FFI 静态库） | MIT |
| [slotmap](https://github.com/orlp/slotmap) (`taffy` 传递依赖) | Generational arena 存储 | Zlib |
| [rustc-hash](https://github.com/rust-lang/rustc-hash) (`taffy` 传递依赖) | 布局内部哈希表 | MIT OR Apache-2.0 |
| [smallvec](https://github.com/servo/rust-smallvec) (`taffy` 传递依赖) | 布局内联小数组 | MIT OR Apache-2.0 |
| [version_check](https://github.com/SergioBenitez/version_check) (`slotmap` 构建依赖) | 编译期 rustc 版本探测 | MIT OR Apache-2.0 |
| [stb_image](https://github.com/nothings/stb) (`src/render/stb_image_impl.cpp`) | 单 TU PNG/JPEG 等图片解码（无外部图形解码库） | Public Domain / MIT |
| [DejaVu Sans 2.37 子集](https://dejavu-fonts.github.io/) (`src/render/embedded_fallback_font.cpp`) | 内嵌 14.3 KiB ASCII/Latin 兜底字体 | Bitstream Vera / Public Domain |
| `tsfg` (`v1.0.0-rc.8`) | 静态 TypeScript 游戏脚本引擎（VM `.tbc` + AOT + `.tpak`） | MIT |
| Vulkan Headers / Loader（系统 / Vulkan SDK） | 原生 Vulkan 图形接口（运行期动态加载） | Apache-2.0 |

## 注意事项

- **零废弃重依赖**：Dong v2 已彻底移除 FreeType、msdfgen、Lexbor、Yoga、QuickJS、FFmpeg、SDL3、SDL_shadercross 与 `in-dreaming/gpu` 子模块。
- **着色器源码**：`dong/backends/gpu/shaders/*.slang` 为 Dong 项目一部分（MIT）；离线预编译产物内嵌于 `dong/backends/gpu/generated_shaders/dong_shaders_embedded.hpp`，运行期零着色器编译器依赖。
- **内嵌兜底字体**：`embedded_fallback_font.cpp` 仅包含 U+0020–U+007E 及少量常用标点的 DejaVu Sans 2.37 精简子集，遵循 Bitstream Vera 许可条款与 DejaVu 公共领域声明。
- **系统字体**：运行期解析的 CJK / Symbol / Emoji 字体由宿主操作系统或用户自行分发，不在 Dong 仓库内打包。
- 完整 HarfBuzz 许可文本见 `dong/third_party/harfbuzz/COPYING`。

如有许可证疑问，请在 Issue 中讨论。
