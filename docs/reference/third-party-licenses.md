# 第三方许可证

Dong 本体采用 [MIT License](../LICENSE)。以下为主要 bundled 依赖及其许可证。

| 依赖 | 用途 | 许可证 |
|------|------|--------|
| `in-dreaming/gpu`（含 `slang-rhi` / [Slang](https://github.com/shader-slang/slang)） | 跨平台 GPU RHI、窗口输入与 Slang 着色器编译 | MIT / Apache-2.0 with LLVM Exception |
| `tsfg` (`v1.0.0-rc.2`) | 静态 TypeScript 游戏脚本引擎（VM `.tbc` + AOT 原生模块） | MIT |
| [Lexbor](https://github.com/lexbor/lexbor) | HTML 解析 | Apache-2.0 |
| [Yoga](https://github.com/facebook/yoga) | Flexbox 布局 | MIT |
| [FreeType](https://freetype.org/) | 字体光栅化 | [FTL / GPLv2 双许可](https://freetype.org/license.html) |
| [HarfBuzz](https://harfbuzz.github.io/) | 文本整形 | Old MIT |
| [msdfgen](https://github.com/Chlumsky/msdfgen) | MSDF 字体 | MIT |
| [FFmpeg](https://ffmpeg.org/) | 视频解码（可选 plugin） | LGPL 2.1+ / GPL 2+（按组件） |

完整许可证文本位于 `dong/third_party/<name>/` 各目录。

## 注意事项

- **FFmpeg**：仅在使用视频 plugin 时链接；分发时需遵守 LGPL/GPL 要求
- **FreeType**：默认 FTL 许可；若修改 FreeType 源码需关注 GPL 选项
- **着色器**：Slang（`.slang`）源码为 Dong 项目一部分（MIT）

如有许可证疑问，请在 Issue 中讨论。
