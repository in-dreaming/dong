#include "slug_text_system_v2.hpp"

#include <cmath>
#include <mutex>

namespace dong::render::slug {

namespace {

// Decode one UTF-8 codepoint starting at `pos`; advances `pos` by 1..4 bytes.
uint32_t decodeUtf8(std::string_view s, size_t& pos) noexcept {
    if (pos >= s.size()) return 0;
    const uint8_t b0 = static_cast<uint8_t>(s[pos]);
    if (b0 < 0x80u) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xE0u) == 0xC0u && pos + 1 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        if ((b1 & 0xC0u) == 0x80u) {
            const uint32_t cp = ((static_cast<uint32_t>(b0 & 0x1Fu)) << 6) | (b1 & 0x3Fu);
            if (cp >= 0x80u) {
                pos += 2;
                return cp;
            }
        }
    } else if ((b0 & 0xF0u) == 0xE0u && pos + 2 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
            const uint32_t cp = ((static_cast<uint32_t>(b0 & 0x0Fu)) << 12) |
                                ((static_cast<uint32_t>(b1 & 0x3Fu)) << 6) |
                                (b2 & 0x3Fu);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                pos += 3;
                return cp;
            }
        }
    } else if ((b0 & 0xF8u) == 0xF0u && pos + 3 < s.size()) {
        const uint8_t b1 = static_cast<uint8_t>(s[pos + 1]);
        const uint8_t b2 = static_cast<uint8_t>(s[pos + 2]);
        const uint8_t b3 = static_cast<uint8_t>(s[pos + 3]);
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
            const uint32_t cp = ((static_cast<uint32_t>(b0 & 0x07u)) << 18) |
                                ((static_cast<uint32_t>(b1 & 0x3Fu)) << 12) |
                                ((static_cast<uint32_t>(b2 & 0x3Fu)) << 6) |
                                (b3 & 0x3Fu);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                pos += 4;
                return cp;
            }
        }
    }
    ++pos;
    return 0xFFFDu;
}

uint32_t packPremulColor(uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept {
    const uint32_t pr = (static_cast<uint32_t>(r) * a + 127u) / 255u;
    const uint32_t pg = (static_cast<uint32_t>(g) * a + 127u) / 255u;
    const uint32_t pb = (static_cast<uint32_t>(b) * a + 127u) / 255u;
    return (pr << 24) | (pg << 16) | (pb << 8) | static_cast<uint32_t>(a);
}

void pushShapedGlyph(const RegistryShapedGlyph& g,
                     uint32_t base_cluster,
                     FontHandle handle,
                     const FontFaceMetrics& m,
                     std::vector<ShapedGlyphV2>& out) {
    ShapedGlyphV2 sg{};
    sg.glyph_id = g.glyph_id;
    sg.cluster = base_cluster + g.cluster;
    sg.x_advance = static_cast<float>(g.x_advance);
    sg.x_offset = static_cast<float>(g.x_offset);
    sg.y_offset = static_cast<float>(g.y_offset);
    sg.font_handle = handle;
    sg.units_per_em = m.units_per_em;
    sg.ascender = m.ascender;
    sg.descender = m.descender;
    sg.line_gap = m.line_gap;
    out.push_back(sg);
}

void reverseGlyphClustersToLogical(std::vector<RegistryShapedGlyph>& glyphs) {
    if (glyphs.size() <= 1u) return;
    // Reverse order of cluster groups while keeping intra-cluster glyph order intact,
    // so L2 cluster reversal during line layout restores HarfBuzz's exact visual glyph order.
    struct Range { size_t begin; size_t end; };
    std::vector<Range> ranges;
    size_t i = 0;
    while (i < glyphs.size()) {
        size_t j = i + 1u;
        const uint32_t cl = glyphs[i].cluster;
        while (j < glyphs.size() && glyphs[j].cluster == cl) {
            ++j;
        }
        ranges.push_back(Range{i, j});
        i = j;
    }
    if (ranges.size() <= 1u) return;
    std::vector<RegistryShapedGlyph> reordered;
    reordered.reserve(glyphs.size());
    for (size_t ri = ranges.size(); ri > 0u; --ri) {
        const auto& r = ranges[ri - 1u];
        for (size_t k = r.begin; k < r.end; ++k) {
            reordered.push_back(glyphs[k]);
        }
    }
    glyphs.swap(reordered);
}

uint64_t makeCacheFontId(FontHandle handle, const FontFaceEntry& face,
                         const FontVariationParams* vars) noexcept {
    if (!vars || !face.isVariable()) {
        return handle;
    }
    const uint64_t vh = hashFontVariation(*vars);
    // Derive a deterministic distinct cache namespace preserving high entropy from handle & variation.
    uint64_t mixed = handle ^ (vh * 0x9e3779b97f4a7c15ULL);
    mixed ^= mixed >> 30;
    mixed *= 0xbf58476d1ce4e5b9ULL;
    mixed ^= mixed >> 27;
    return mixed | (1ULL << 63); // keep variable instances separated from static handle space
}

} // namespace

uint32_t premultiplyRgba8(uint32_t straight_rgba8) noexcept {
    const uint8_t r = static_cast<uint8_t>((straight_rgba8 >> 24) & 0xFFu);
    const uint8_t g = static_cast<uint8_t>((straight_rgba8 >> 16) & 0xFFu);
    const uint8_t b = static_cast<uint8_t>((straight_rgba8 >> 8) & 0xFFu);
    const uint8_t a = static_cast<uint8_t>(straight_rgba8 & 0xFFu);
    return packPremulColor(r, g, b, a);
}

SlugTextSystemV2::SlugTextSystemV2(const SlugCacheConfig& cache_config)
    : slug_cache_(cache_config) {}

FontHandle SlugTextSystemV2::registerFace(const std::shared_ptr<const FontFaceEntry>& entry) {
    if (!entry) return kInvalidFontHandle;
    const FontFaceKey key{entry->path(), entry->faceIndex()};
    std::unique_lock<std::shared_mutex> lock(faces_mutex_);
    auto it = handle_by_key_.find(key);
    if (it != handle_by_key_.end()) {
        return it->second;
    }
    const FontHandle handle = next_handle_++;
    handle_by_key_.emplace(key, handle);
    faces_by_handle_.emplace(handle, entry);
    return handle;
}

FontHandle SlugTextSystemV2::registerFontFile(std::string_view path, uint32_t face_index) {
    auto entry = registry_.getOrLoadFace(path, face_index);
    if (!entry) return kInvalidFontHandle;
    return registerFace(entry);
}

void SlugTextSystemV2::addFallbackFont(FontHandle handle) {
    if (handle == kInvalidFontHandle) return;
    std::unique_lock<std::shared_mutex> lock(faces_mutex_);
    for (FontHandle h : fallback_handles_) {
        if (h == handle) return;
    }
    fallback_handles_.push_back(handle);
}

void SlugTextSystemV2::setMissingCodepointResolver(MissingCodepointResolverFn fn,
                                                   void* user_data) noexcept {
    std::unique_lock<std::shared_mutex> lock(faces_mutex_);
    missing_cp_resolver_ = fn;
    missing_cp_user_data_ = user_data;
}

std::shared_ptr<const FontFaceEntry> SlugTextSystemV2::resolveFace(FontHandle handle) const {
    if (handle == kInvalidFontHandle) return nullptr;
    std::shared_lock<std::shared_mutex> lock(faces_mutex_);
    auto it = faces_by_handle_.find(handle);
    return (it == faces_by_handle_.end()) ? nullptr : it->second;
}

bool SlugTextSystemV2::textShaperCallback(void* user_data,
                                          std::string_view utf8_slice,
                                          const FontRequestParams& params,
                                          std::vector<ShapedGlyphV2>& out_glyphs) {
    if (!user_data) return false;
    return static_cast<SlugTextSystemV2*>(user_data)->shape(utf8_slice, params, out_glyphs);
}

bool SlugTextSystemV2::shape(std::string_view utf8_slice,
                             const FontRequestParams& params,
                             std::vector<ShapedGlyphV2>& out_glyphs) const {
    out_glyphs.clear();
    if (utf8_slice.empty()) return true;

    std::shared_ptr<const FontFaceEntry> primary;
    std::vector<std::pair<FontHandle, std::shared_ptr<const FontFaceEntry>>> fallbacks;
    MissingCodepointResolverFn missing_resolver = nullptr;
    void* missing_ud = nullptr;
    {
        std::shared_lock<std::shared_mutex> lock(faces_mutex_);
        auto pit = faces_by_handle_.find(params.font_handle);
        if (pit != faces_by_handle_.end()) {
            primary = pit->second;
        }
        fallbacks.reserve(fallback_handles_.size());
        for (FontHandle fh : fallback_handles_) {
            if (fh == params.font_handle) continue;
            auto fit = faces_by_handle_.find(fh);
            if (fit != faces_by_handle_.end()) {
                fallbacks.emplace_back(fh, fit->second);
            }
        }
        missing_resolver = missing_cp_resolver_;
        missing_ud = missing_cp_user_data_;
    }
    if (!primary) return false;

    const char* lang_cstr = nullptr;
    std::string lang_owned;
    if (!params.lang.empty()) {
        lang_owned.assign(params.lang.data(), params.lang.size());
        lang_cstr = lang_owned.c_str();
    }

    const FontVariationParams vars{
        static_cast<float>(params.font_weight > 0u ? params.font_weight : 400u),
        params.width_pct > 0.0f ? params.width_pct : 100.0f,
        params.italic,
        params.font_size,
    };
    const int8_t dir_override = params.is_rtl ? -1 : 1;

    // Fast path: no fallbacks or dynamic resolver configured, shape whole slice once.
    if (fallbacks.empty() && !missing_resolver) {
        std::vector<RegistryShapedGlyph> tmp;
        bool shaped_rtl = false;
        const FontVariationParams* vp = primary->isVariable() ? &vars : nullptr;
        if (!FontFaceRegistry::shapeUtf8(*primary, utf8_slice, tmp, nullptr, lang_cstr, vp, dir_override, &shaped_rtl)) {
            return false;
        }
        if (shaped_rtl) {
            reverseGlyphClustersToLogical(tmp);
        }
        const FontFaceMetrics& m = primary->metrics();
        out_glyphs.reserve(tmp.size());
        for (const auto& g : tmp) {
            pushShapedGlyph(g, 0, params.font_handle, m, out_glyphs);
        }
        return true;
    }

    auto isEmojiPresentation = [](uint32_t cp) noexcept -> bool {
        return (cp >= 0x1F000u && cp <= 0x1F2FFu) ||
               (cp >= 0x1F300u && cp <= 0x1FAFFu) ||
               (cp >= 0x231Au && cp <= 0x23FAu) ||
               (cp >= 0x2600u && cp <= 0x27BFu) ||
               (cp >= 0x25AAu && cp <= 0x25FEu) ||
               (cp >= 0x2B05u && cp <= 0x2B55u) ||
               cp == 0x203Cu || cp == 0x2049u || cp == 0x2122u || cp == 0x2139u ||
               (cp >= 0x2194u && cp <= 0x21AAu) ||
               cp == 0x3030u || cp == 0x303Du || cp == 0x3297u || cp == 0x3299u ||
               cp == 0x200Du || cp == 0xFE0Fu;
    };
    auto isRegionalIndicator = [](uint32_t cp) noexcept -> bool {
        return cp >= 0x1F1E6u && cp <= 0x1F1FFu;
    };
    auto isSkinToneModifier = [](uint32_t cp) noexcept -> bool {
        return cp >= 0x1F3FBu && cp <= 0x1F3FFu;
    };

    struct CpSpan {
        uint32_t cp;
        size_t start;
        size_t end;
    };
    std::vector<CpSpan> cps;
    size_t pos = 0;
    while (pos < utf8_slice.size()) {
        const size_t cp_start = pos;
        const uint32_t cp = decodeUtf8(utf8_slice, pos);
        cps.push_back(CpSpan{cp, cp_start, pos});
    }

    // Itemize contiguous runs by font coverage while keeping emoji clusters intact.
    struct Run {
        FontHandle handle;
        const FontFaceEntry* face;
        size_t start;
        size_t end;
    };
    std::vector<Run> runs;
    size_t ci = 0;
    while (ci < cps.size()) {
        size_t cj = ci + 1;
        const uint32_t base_cp = cps[ci].cp;
        bool has_vs15 = false;
        bool has_vs16 = false;
        bool has_zwj = false;
        bool has_emoji_mod = false;
        bool is_ri_pair = false;

        if (isRegionalIndicator(base_cp) && cj < cps.size() && isRegionalIndicator(cps[cj].cp)) {
            is_ri_pair = true;
            ++cj;
        }
        while (cj < cps.size()) {
            const uint32_t m = cps[cj].cp;
            if (isSkinToneModifier(m) || m == 0x20E3u) {
                has_emoji_mod = true;
                ++cj;
            } else if (m == 0xFE0Fu) {
                has_vs16 = true;
                ++cj;
            } else if (m == 0xFE0Eu) {
                has_vs15 = true;
                ++cj;
            } else if (m == 0x200Du && cj + 1 < cps.size()) {
                has_zwj = true;
                cj += 2;
            } else if (m >= 0xE0020u && m <= 0xE007Fu) {
                has_emoji_mod = true;
                ++cj;
            } else {
                break;
            }
        }

        const size_t cluster_start = cps[ci].start;
        const size_t cluster_end = cps[cj - 1].end;
        ci = cj;

        FontHandle chosen_handle = params.font_handle;
        const FontFaceEntry* chosen_face = primary.get();

        uint32_t gid = 0;
        const bool primary_has = FontFaceRegistry::getNominalGlyph(*primary, base_cp, gid) && gid != 0;
        const bool primary_is_color = primary->metrics().has_color_png ||
                                      primary->metrics().has_color_layers ||
                                      primary->metrics().has_color_paint;
        const bool prefer_color = !has_vs15 && !primary_is_color &&
                                  (has_vs16 || has_zwj || has_emoji_mod || is_ri_pair || isEmojiPresentation(base_cp));

        if (!primary_has || prefer_color) {
            if (prefer_color) {
                for (const auto& [fh, fe] : fallbacks) {
                    if (!(fe->metrics().has_color_png || fe->metrics().has_color_layers || fe->metrics().has_color_paint)) {
                        continue;
                    }
                    uint32_t fgid = 0;
                    if (FontFaceRegistry::getNominalGlyph(*fe, base_cp, fgid) && fgid != 0) {
                        chosen_handle = fh;
                        chosen_face = fe.get();
                        break;
                    }
                }
            }
            if (chosen_handle == params.font_handle && !primary_has) {
                for (const auto& [fh, fe] : fallbacks) {
                    uint32_t fgid = 0;
                    if (FontFaceRegistry::getNominalGlyph(*fe, base_cp, fgid) && fgid != 0) {
                        chosen_handle = fh;
                        chosen_face = fe.get();
                        break;
                    }
                }
            }
            // On-demand dynamic fallback lookup when no registered face covers this codepoint.
            if (chosen_handle == params.font_handle && !primary_has && missing_resolver &&
                base_cp >= 0x20u && base_cp != 0xFE0Fu && base_cp != 0xFE0Eu && base_cp != 0x200Du) {
                const FontHandle dyn_h = missing_resolver(missing_ud, base_cp, params.font_handle, prefer_color);
                if (dyn_h != kInvalidFontHandle && dyn_h != params.font_handle) {
                    if (auto dyn_face = resolveFace(dyn_h)) {
                        uint32_t dgid = 0;
                        if (FontFaceRegistry::getNominalGlyph(*dyn_face, base_cp, dgid) && dgid != 0) {
                            bool exists = false;
                            for (const auto& [fh, _] : fallbacks) {
                                if (fh == dyn_h) {
                                    exists = true;
                                    break;
                                }
                            }
                            if (!exists) {
                                fallbacks.emplace_back(dyn_h, dyn_face);
                            }
                            chosen_handle = dyn_h;
                            chosen_face = fallbacks.back().second.get();
                            for (const auto& [fh, fe] : fallbacks) {
                                if (fh == dyn_h) {
                                    chosen_face = fe.get();
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }

        if (!runs.empty() && runs.back().handle == chosen_handle) {
            runs.back().end = cluster_end;
        } else {
            runs.push_back(Run{chosen_handle, chosen_face, cluster_start, cluster_end});
        }
    }

    std::vector<RegistryShapedGlyph> tmp;
    for (const auto& r : runs) {
        tmp.clear();
        const std::string_view sub = utf8_slice.substr(r.start, r.end - r.start);
        bool shaped_rtl = false;
        const FontVariationParams* vp = r.face->isVariable() ? &vars : nullptr;
        if (!FontFaceRegistry::shapeUtf8(*r.face, sub, tmp, nullptr, lang_cstr, vp, dir_override, &shaped_rtl)) {
            return false;
        }
        if (shaped_rtl) {
            reverseGlyphClustersToLogical(tmp);
        }
        const FontFaceMetrics& m = r.face->metrics();
        for (const auto& g : tmp) {
            pushShapedGlyph(g, static_cast<uint32_t>(r.start), r.handle, m, out_glyphs);
        }
    }
    return true;
}

bool SlugTextSystemV2::ensureSlugGlyph(const FontFaceEntry& face,
                                       FontHandle font_handle,
                                       uint32_t glyph_id,
                                       const FontVariationParams* vars,
                                       GlyphEntryV2& out_entry,
                                       SlugEmitStats& stats) {
    const uint64_t cache_font_id = makeCacheFontId(font_handle, face, vars);
    if (slug_cache_.getGlyph(cache_font_id, glyph_id, out_entry)) {
        ++stats.cache_hits;
        return true;
    }

    std::vector<QuadraticBezier> curves;
    BBox bbox;
    if (!FontFaceRegistry::getGlyphOutline(face, glyph_id, curves, &bbox, vars) || curves.empty() || !bbox.valid()) {
        ++stats.skipped_empty_glyphs;
        return false;
    }

    if (!slug_cache_.insertGlyph(cache_font_id, glyph_id, curves, bbox, out_entry)) {
        ++stats.skipped_empty_glyphs;
        return false;
    }
    ++stats.cache_inserts;
    return true;
}

void SlugTextSystemV2::appendSingleSlugInstance(const GlyphEntryV2& entry,
                                                float glyph_x,
                                                float glyph_y,
                                                float font_size,
                                                uint32_t units_per_em,
                                                uint32_t color_premul_rgba8,
                                                uint32_t clip_index,
                                                std::vector<DongSlugGlyphInstanceV2>& out_instances) const {
    const float scale = (units_per_em > 0) ? (font_size / static_cast<float>(units_per_em)) : font_size;
    // 1 px AA margin in EM space so edge pixels do not truncate subpixel coverage.
    const float pad_em = (font_size > 1e-3f) ? (1.0f / font_size) : 0.0f;

    const float em_x0 = entry.bbox.min_x - pad_em;
    const float em_x1 = entry.bbox.max_x + pad_em;
    const float em_y_bottom = entry.bbox.min_y - pad_em;
    const float em_y_top = entry.bbox.max_y + pad_em;

    // EM space is Y-up; screen space is Y-down.
    const float quad_x = glyph_x + em_x0 * scale;
    const float quad_w = (em_x1 - em_x0) * scale;
    const float quad_y = glyph_y - em_y_top * scale;
    const float quad_h = (em_y_top - em_y_bottom) * scale;

    out_instances.push_back(buildGlyphInstanceV2(
        entry,
        quad_x, quad_y, quad_w, quad_h,
        em_x0, em_y_top, em_x1, em_y_bottom,
        color_premul_rgba8,
        clip_index,
        0));
}

SlugEmitStats SlugTextSystemV2::emitGlyphInstances(
    const ParagraphLayout& layout,
    float origin_x,
    float origin_y,
    uint32_t clip_index,
    std::vector<DongSlugGlyphInstanceV2>& out_slug_instances,
    std::vector<ColorEmojiDrawV2>* out_emoji_draws,
    bool input_colors_premultiplied) {
    SlugEmitStats stats{};
    std::vector<ColorGlyphLayer> colr_layers;

    for (const auto& run : layout.positioned_runs) {
        if (run.glyph_count == 0) continue;
        auto face = resolveFace(run.font_handle);
        if (!face) continue;

        const FontFaceMetrics& metrics = face->metrics();
        const uint32_t upem = metrics.units_per_em;
        const float scale = (upem > 0) ? (run.font_size / static_cast<float>(upem)) : 1.0f;
        const uint32_t run_color = input_colors_premultiplied
                                       ? run.color_rgba8
                                       : premultiplyRgba8(run.color_rgba8);
        const uint32_t ppem = static_cast<uint32_t>(std::max(1.0f, std::ceil(run.font_size)));

        const size_t end = std::min<size_t>(
            static_cast<size_t>(run.glyph_offset) + run.glyph_count,
            layout.positioned_glyphs.size());

        const FontVariationParams run_vars{
            static_cast<float>(run.font_weight > 0u ? run.font_weight : 400u),
            run.width_pct > 0.0f ? run.width_pct : 100.0f,
            run.italic,
            run.font_size,
        };
        const FontVariationParams* vp = face->isVariable() ? &run_vars : nullptr;

        for (size_t gi = run.glyph_offset; gi < end; ++gi) {
            const auto& g = layout.positioned_glyphs[gi];
            const float gx = origin_x + g.x;
            const float gy = origin_y + g.y;

            // 1) Color emoji check (only pay the query when the face actually has color tables).
            if (metrics.has_color_png || metrics.has_color_layers || metrics.has_color_paint) {
                const ColorGlyphInfo cinfo = FontFaceRegistry::detectColorGlyph(*face, g.glyph_id, ppem);
                if (cinfo.has_layers) {
                    colr_layers.clear();
                    if (FontFaceRegistry::getColorGlyphLayers(*face, g.glyph_id, colr_layers)) {
                        for (const auto& layer : colr_layers) {
                            GlyphEntryV2 lentry{};
                            if (!ensureSlugGlyph(*face, run.font_handle, layer.glyph_id, vp, lentry, stats)) {
                                continue;
                            }
                            const uint32_t lcolor = layer.is_foreground
                                                        ? run_color
                                                        : packPremulColor(layer.r, layer.g, layer.b, layer.a);
                            appendSingleSlugInstance(lentry, gx, gy, run.font_size, 1u,
                                                     lcolor, clip_index, out_slug_instances);
                            ++stats.colr_layers_emitted;
                            ++stats.slug_glyphs_emitted;
                        }
                        continue;
                    }
                }
                if (cinfo.has_png || cinfo.has_paint) {
                    if (out_emoji_draws) {
                        const float asc_px = metrics.ascender * scale;
                        const float desc_px = metrics.descender * scale; // negative
                        const float box_h = (asc_px - desc_px > 0.0f) ? (asc_px - desc_px) : run.font_size;
                        const float box_w = (g.x_advance > 0.0f) ? g.x_advance : run.font_size;
                        const uint32_t run_a = run_color & 0xFFu;
                        const uint32_t emoji_tint = (run_a << 24u) | (run_a << 16u) | (run_a << 8u) | run_a;
                        out_emoji_draws->push_back(ColorEmojiDrawV2{
                            run.font_handle,
                            g.glyph_id,
                            gx,
                            gy - asc_px,
                            box_w,
                            box_h,
                            emoji_tint,
                            clip_index,
                            ppem,
                            !cinfo.has_png && cinfo.has_paint,
                        });
                    }
                    ++stats.emoji_glyphs_emitted;
                    continue;
                }
            }

            // 2) Standard monochrome Slug vector glyph.
            GlyphEntryV2 entry{};
            if (!ensureSlugGlyph(*face, run.font_handle, g.glyph_id, vp, entry, stats)) {
                continue;
            }
            // Note: PositionedGlyphRun stores font_size (px); SlugCacheV2 stores EM-normalized curves.
            // Pass units_per_em = 1 because FontFaceRegistry::getGlyphOutline outputs 1.0 = 1 EM!
            appendSingleSlugInstance(entry, gx, gy, run.font_size, 1u,
                                     run_color, clip_index, out_slug_instances);
            ++stats.slug_glyphs_emitted;
        }
    }
    return stats;
}

void reverseGlyphClustersToLogical(std::vector<RegistryShapedGlyph>& glyphs) {
    if (glyphs.size() <= 1u) return;
    // Reverse order of cluster groups while keeping intra-cluster glyph order intact,
    // so L2 cluster reversal during line layout restores HarfBuzz's exact visual glyph order.
    struct Range { size_t begin; size_t end; };
    std::vector<Range> ranges;
    size_t i = 0;
    while (i < glyphs.size()) {
        size_t j = i + 1u;
        const uint32_t cl = glyphs[i].cluster;
        while (j < glyphs.size() && glyphs[j].cluster == cl) {
            ++j;
        }
        ranges.push_back(Range{i, j});
        i = j;
    }
    if (ranges.size() <= 1u) return;
    std::vector<RegistryShapedGlyph> reordered;
    reordered.reserve(glyphs.size());
    for (size_t ri = ranges.size(); ri > 0u; --ri) {
        const auto& r = ranges[ri - 1u];
        for (size_t k = r.begin; k < r.end; ++k) {
            reordered.push_back(glyphs[k]);
        }
    }
    glyphs.swap(reordered);
}

uint64_t makeCacheFontId(FontHandle handle, const FontFaceEntry& face,
                         const FontVariationParams* vars) noexcept {
    if (!vars || !face.isVariable()) {
        return handle;
    }
    const uint64_t vh = hashFontVariation(*vars);
    // Derive a deterministic distinct cache namespace preserving high entropy from handle & variation.
    uint64_t mixed = handle ^ (vh * 0x9e3779b97f4a7c15ULL);
    mixed ^= mixed >> 30;
    mixed *= 0xbf58476d1ce4e5b9ULL;
    mixed ^= mixed >> 27;
    return mixed | (1ULL << 63); // keep variable instances separated from static handle space
}

} // namespace dong::render::slug
