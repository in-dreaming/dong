#include "../src/render/render_ir_v2.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <type_traits>

// Optional heap allocation counter for verifying steady-state 0 allocations.
// Disabled under ASan because ASan provides its own allocator interceptors.
#if !defined(__SANITIZE_ADDRESS__)
static std::atomic<bool> g_track_allocs{false};
static std::atomic<size_t> g_alloc_count{0};

void* operator new(std::size_t size) {
    if (g_track_allocs.load(std::memory_order_relaxed)) {
        g_alloc_count.fetch_add(1, std::memory_order_relaxed);
    }
    if (void* p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    std::abort();
}

void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

void* operator new[](std::size_t size) {
    if (g_track_allocs.load(std::memory_order_relaxed)) {
        g_alloc_count.fetch_add(1, std::memory_order_relaxed);
    }
    if (void* p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    std::abort();
}

void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
#endif

namespace {

using namespace dong::render::v2;

int g_failures = 0;

void checkTrue(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        g_failures++;
    }
}

void checkNear(float a, float b, float eps, const char* expr, int line) {
    if (!(std::fabs(a - b) <= eps)) {
        std::fprintf(stderr, "FAIL line %d: %s (actual=%.3f expected=%.3f)\n",
                     line, expr, static_cast<double>(a), static_cast<double>(b));
        g_failures++;
    }
}

#define CHECK(x) checkTrue((x), #x, __LINE__)
#define CHECK_NEAR(a, b) checkNear((a), (b), 1e-3f, #a " ~= " #b, __LINE__)

static_assert(sizeof(DisplayItemV2) <= 48, "DisplayItemV2 <= 48");
static_assert(std::is_trivially_copyable_v<DisplayItemV2>, "trivially copyable");
static_assert(sizeof(GPUCommandV2) <= 32, "GPUCommandV2 <= 32");
static_assert(std::is_trivially_copyable_v<GPUCommandV2>, "trivially copyable");

DongSlugGlyphInstanceV2 makeGlyph(float x, float y, float w, float h, uint32_t rgba8) {
    DongSlugGlyphInstanceV2 g{};
    g.rect[0] = x;
    g.rect[1] = y;
    g.rect[2] = w;
    g.rect[3] = h;
    g.color_rgba8 = rgba8;
    g.clip_index = DONG_NO_CLIP_INDEX;
    return g;
}

// Simulates a game_ui2-like scene:
// - 22 rects
// - 18 rounded rects (some with images/shadows/gradients)
// - 28 non-overlapping text runs sitting on top of their button/panel rects
// - 4 overlapping modal badges drawn on top of text runs
// Plus compares in-order coalescing vs spatial disjoint bucketing.
void testGameUi2Batching() {
    DisplayListV2 list;
    DrawListEmitterV2 emit(list);
    constexpr uint32_t kAtlasId = 7u;
    constexpr uint32_t kFontId = 1u;

    // 22 solid rects + paired non-overlapping text runs (arranged on a grid).
    for (int i = 0; i < 22; ++i) {
        const float col = static_cast<float>(i % 5);
        const float row = static_cast<float>(i / 5);
        const float x = 16.0f + col * 190.0f;
        const float y = 16.0f + row * 72.0f;
        emit.emitRect(RectF{x, y, 176.0f, 56.0f}, packRgba8Premul(32, 48, 72, 240));
        DongSlugGlyphInstanceV2 glyphs[2] = {
            makeGlyph(x + 12.0f, y + 16.0f, 12.0f, 20.0f, packRgba8Premul(255, 255, 255, 255)),
            makeGlyph(x + 26.0f, y + 16.0f, 12.0f, 20.0f, packRgba8Premul(255, 255, 255, 255)),
        };
        emit.emitGlyphRun(RectF{x + 12.0f, y + 16.0f, 120.0f, 24.0f}, kFontId, glyphs, 2u);
    }

    // 18 rounded rects (mix of fill, stroke, image atlas icon, gradient, shadow) + 6 text runs.
    const CornerRadiiV2 rad{8.0f, 8.0f, 4.0f, 4.0f};
    const DongGradientStopV2 stops[2] = {
        {{0.1f, 0.2f, 0.5f, 1.0f}, 0.0f, {0.0f, 0.0f, 0.0f}},
        {{0.4f, 0.6f, 0.9f, 1.0f}, 1.0f, {0.0f, 0.0f, 0.0f}},
    };
    for (int i = 0; i < 18; ++i) {
        const float col = static_cast<float>(i % 6);
        const float row = static_cast<float>(i / 6);
        const float x = 16.0f + col * 160.0f;
        const float y = 400.0f + row * 80.0f;
        if (i % 5 == 0) {
            emit.emitImage(RectF{x, y, 144.0f, 60.0f}, kAtlasId,
                           UvRectV2{0.0f, 0.0f, 0.25f, 0.25f},
                           0xFFFFFFFFu, rad, true);
        } else if (i % 5 == 1) {
            emit.emitLinearGradient(RectF{x, y, 144.0f, 60.0f}, rad, 1.57f, stops, 2u);
        } else if (i % 5 == 2) {
            emit.emitRoundedRect(RectF{x, y, 144.0f, 60.0f},
                                 packRgba8Premul(80, 120, 200, 255), rad, 2.0f);
        } else {
            emit.emitRoundedRect(RectF{x, y, 144.0f, 60.0f},
                                 packRgba8Premul(50, 70, 100, 255), rad, 0.0f);
        }
        if (i < 6) {
            DongSlugGlyphInstanceV2 g =
                makeGlyph(x + 10.0f, y + 18.0f, 10.0f, 18.0f, 0xFFFFFFFFu);
            emit.emitGlyphRun(RectF{x + 10.0f, y + 18.0f, 100.0f, 20.0f}, kFontId, &g, 1u);
        }
    }

    // 4 overlapping modal badges rendered directly ON TOP of the first 4 text runs.
    for (int i = 0; i < 4; ++i) {
        const float x = 16.0f + static_cast<float>(i) * 190.0f + 80.0f;
        const float y = 16.0f + 12.0f;
        emit.emitRoundedRect(RectF{x, y, 40.0f, 24.0f},
                             packRgba8Premul(220, 40, 40, 255),
                             CornerRadiiV2{12.0f, 12.0f, 12.0f, 12.0f});
    }

    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 naive_stream;
    GPUCommandStreamV2 bucket_stream;

    BatchCompilerOptionsV2 naive_opts{};
    naive_opts.enable_spatial_bucketing = false;
    compiler.compile(list, naive_stream, naive_opts);

    BatchCompilerOptionsV2 bucket_opts{};
    bucket_opts.enable_spatial_bucketing = true;
    compiler.compile(list, bucket_stream, bucket_opts);

    std::printf("game_ui2 sim (%zu items): naive_draws=%u -> bucketed_draws=%u\n",
                list.items.size(), naive_stream.draw_call_count, bucket_stream.draw_call_count);

    CHECK(list.items.size() == 22u + 22u + 18u + 6u + 4u);
    CHECK(naive_stream.draw_call_count >= 50u);
    CHECK(bucket_stream.draw_call_count <= 6u);
    CHECK(bucket_stream.draw_call_count == 3u); // Uber(40) -> Slug(28) -> Uber(4 badges)
    CHECK(bucket_stream.uber_instances.size() == 44u);
    CHECK(bucket_stream.slug_instances.size() == 22u * 2u + 6u);
    CHECK(bucket_stream.gradient_stops.size() == 8u); // 4 linear gradients * 2 stops

    // Verify draw ordering: badges must be in the final UberQuadBatch AFTER SlugTextBatch.
    CHECK(bucket_stream.commands.size() == 3u);
    CHECK(bucket_stream.commands[0].kind == GPUCommandKindV2::UberQuadBatch);
    CHECK(bucket_stream.commands[0].count == 40u);
    CHECK(bucket_stream.commands[0].resource_id == kAtlasId);
    CHECK(bucket_stream.commands[1].kind == GPUCommandKindV2::SlugTextBatch);
    CHECK(bucket_stream.commands[1].count == 50u);
    CHECK(bucket_stream.commands[2].kind == GPUCommandKindV2::UberQuadBatch);
    CHECK(bucket_stream.commands[2].count == 4u);
}

void testOverlapOrderAndShadowExpansion() {
    DisplayListV2 list;
    DrawListEmitterV2 emit(list);
    DongSlugGlyphInstanceV2 g = makeGlyph(20.0f, 20.0f, 40.0f, 20.0f, 0xFFFFFFFFu);

    // 1. Base rect at (0,0,100,100)
    emit.emitRect(RectF{0.0f, 0.0f, 100.0f, 100.0f}, packRgba8Premul(10, 10, 10, 255));
    // 2. Text over base rect at (20,20,40,20)
    emit.emitGlyphRun(RectF{20.0f, 20.0f, 40.0f, 20.0f}, 1u, &g, 1u);
    // 3. Outer shadow whose caster is at (110,20,30,20) — caster misses text,
    //    but blur=20 expands left by 60px (110-60=50 < 60), so shadow OVERLAPS text!
    emit.emitShadow(RectF{110.0f, 20.0f, 30.0f, 20.0f},
                    packRgba8Premul(0, 0, 0, 128),
                    CornerRadiiV2{4.0f, 4.0f, 4.0f, 4.0f},
                    20.0f, 0.0f, 0.0f, 0.0f, false);

    // 4. Separate non-overlapping inset shadow far away at (400,400,50,50):
    //    backward scan hits topmost compatible UberQuad batch 2 and coalesces there
    //    (still 3 draw calls total, zero unnecessary movement).
    emit.emitShadow(RectF{400.0f, 400.0f, 50.0f, 50.0f},
                    packRgba8Premul(0, 0, 0, 128),
                    CornerRadiiV2{4.0f, 4.0f, 4.0f, 4.0f},
                    8.0f, 2.0f, 0.0f, 0.0f, true);

    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 stream;
    compiler.compile(list, stream);

    CHECK(stream.commands.size() == 3u);
    CHECK(stream.commands[0].kind == GPUCommandKindV2::UberQuadBatch);
    CHECK(stream.commands[0].count == 1u); // Base rect
    CHECK(stream.commands[1].kind == GPUCommandKindV2::SlugTextBatch);
    CHECK(stream.commands[2].kind == GPUCommandKindV2::UberQuadBatch);
    CHECK(stream.commands[2].count == 2u); // Expanding outer shadow + far inset shadow (after text)
    const auto& outer_sh = stream.uber_instances[stream.commands[2].offset];
    CHECK_NEAR(outer_sh.params[0], static_cast<float>(DONG_UBER_MAT_OUTER_BOX_SHADOW));
    const auto& inset_sh = stream.uber_instances[stream.commands[2].offset + 1u];
    CHECK_NEAR(inset_sh.params[0], static_cast<float>(DONG_UBER_MAT_INSET_BOX_SHADOW));

    // 5. Verify a non-overlapping image_id=5 jumps past SlugText AND incompatible
    //    UberQuad(image_id=9) if it does not overlap them.
    DisplayListV2 list2;
    DrawListEmitterV2 emit2(list2);
    emit2.emitImage(RectF{0.0f, 0.0f, 40.0f, 40.0f}, 5u, UvRectV2{});
    emit2.emitGlyphRun(RectF{10.0f, 10.0f, 20.0f, 20.0f}, 1u, &g, 1u);
    emit2.emitImage(RectF{10.0f, 10.0f, 20.0f, 20.0f}, 9u, UvRectV2{});
    emit2.emitImage(RectF{300.0f, 300.0f, 40.0f, 40.0f}, 5u, UvRectV2{});
    compiler.compile(list2, stream);
    CHECK(stream.commands.size() == 3u);
    CHECK(stream.commands[0].resource_id == 5u && stream.commands[0].count == 2u);
    CHECK(stream.commands[1].kind == GPUCommandKindV2::SlugTextBatch);
    CHECK(stream.commands[2].resource_id == 9u && stream.commands[2].count == 1u);
}

void testExternalScrollSlotInjectionAndClipCulling() {
    DisplayListV2 list;
    DrawListEmitterV2 emit(list);

    const uint16_t outer_scroll = list.addScrollSlot(0.0f, -50.0f);
    const uint16_t inner_scroll = list.addScrollSlot(10.0f, -20.0f, outer_scroll);

    // Clip viewport (0, 0, 200, 100) in un-scrolled space.
    emit.pushClipRoundedRect(RectF{0.0f, 0.0f, 200.0f, 100.0f},
                             CornerRadiiV2{10.0f, 10.0f, 10.0f, 10.0f});
    emit.pushScrollSlot(inner_scroll);

    // Item starts at y=150; with combined scroll y=-70 it lands at y=80 (visible!).
    emit.emitRect(RectF{20.0f, 150.0f, 60.0f, 40.0f}, packRgba8Premul(255, 0, 0, 255));
    DongSlugGlyphInstanceV2 g = makeGlyph(25.0f, 155.0f, 10.0f, 16.0f, 0xFFFFFFFFu);
    emit.emitGlyphRun(RectF{25.0f, 155.0f, 50.0f, 16.0f}, 2u, &g, 1u);

    // Item starts at y=250; at scroll=-70 it lands at y=180 (culled!).
    emit.emitRect(RectF{20.0f, 250.0f, 60.0f, 40.0f}, packRgba8Premul(0, 255, 0, 255));
    emit.popScrollSlot();
    emit.popClip();

    // Snapshot item count; we must NOT rebuild items when scrolling!
    const size_t saved_items = list.items.size();

    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 stream;
    compiler.compile(list, stream);

    CHECK(stream.culled_item_count == 1u);
    CHECK(stream.uber_instances.size() == 1u);
    CHECK_NEAR(stream.uber_instances[0].rect[0], 30.0f); // 20 + 10
    CHECK_NEAR(stream.uber_instances[0].rect[1], 80.0f); // 150 - 70
    CHECK_NEAR(stream.uber_instances[0].clip_radii[0], 10.0f);
    CHECK(stream.slug_instances.size() == 1u);
    CHECK_NEAR(stream.slug_instances[0].rect[0], 35.0f);
    CHECK_NEAR(stream.slug_instances[0].rect[1], 85.0f);
    CHECK(stream.slug_instances[0].clip_index == 0u);
    CHECK(stream.clips.size() == 1u);

    // Now scroll further down (-180 inner => -230 total). Second rect enters view, first exits!
    CHECK(list.setScrollOffset(inner_scroll, 10.0f, -180.0f));
    CHECK(list.items.size() == saved_items);
    compiler.compile(list, stream);

    CHECK(stream.culled_item_count == 2u); // first rect + glyph run culled!
    CHECK(stream.uber_instances.size() == 1u);
    CHECK_NEAR(stream.uber_instances[0].rect[1], 20.0f); // 250 - 230
    CHECK_NEAR(stream.uber_instances[0].color[1], 1.0f); // green rect!
}

void testLayerIsolationAndHostViewAndSteadyStateZeroAllocs() {
    DisplayListV2 list;
    DrawListEmitterV2 emit(list);
    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 stream;

    auto buildFrame = [&]() {
        emit.reset();
        emit.emitRect(RectF{0.0f, 0.0f, 100.0f, 50.0f}, packRgba8Premul(200, 200, 200, 255));
        Mat4V2 tx{};
        tx.m[12] = 32.0f;
        tx.m[13] = 16.0f;
        emit.pushLayer(42ull, 0.5f, &tx);
        emit.emitRect(RectF{0.0f, 0.0f, 60.0f, 40.0f}, packRgba8Premul(255, 0, 0, 255));
        emit.emitHostView(RectF{10.0f, 10.0f, 40.0f, 20.0f}, 99u);
        emit.emitRoundedRect(RectF{0.0f, 0.0f, 60.0f, 40.0f},
                             packRgba8Premul(0, 0, 255, 255), CornerRadiiV2{6.0f, 6.0f, 6.0f, 6.0f});
        emit.popLayer();
        emit.emitRect(RectF{200.0f, 0.0f, 50.0f, 50.0f}, packRgba8Premul(0, 255, 0, 255));
    };

    // Warm up once to establish steady-state buffer capacities.
    compiler.reserve(64u, 16u);
    buildFrame();
    compiler.compile(list, stream);

    CHECK(stream.commands.size() == 7u);
    CHECK(stream.commands[0].kind == GPUCommandKindV2::UberQuadBatch);
    CHECK(stream.commands[1].kind == GPUCommandKindV2::BeginLayer);
    CHECK(stream.commands[1].data.layer.layer_id == 42ull);
    CHECK_NEAR(stream.commands[1].data.layer.opacity, 0.5f);
    CHECK_NEAR(stream.transforms[stream.commands[1].resource_id].m[12], 32.0f);
    CHECK(stream.commands[2].kind == GPUCommandKindV2::UberQuadBatch);
    CHECK(stream.commands[3].kind == GPUCommandKindV2::HostView);
    CHECK(stream.commands[3].count == 99u);
    CHECK(stream.commands[4].kind == GPUCommandKindV2::UberQuadBatch);
    CHECK(stream.commands[5].kind == GPUCommandKindV2::EndLayer);
    CHECK(stream.commands[6].kind == GPUCommandKindV2::UberQuadBatch);

    // Steady-state frames must allocate ZERO bytes on heap!
#if !defined(__SANITIZE_ADDRESS__)
    g_alloc_count.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_relaxed);
    for (int f = 0; f < 10; ++f) {
        buildFrame();
        compiler.compile(list, stream);
    }
    g_track_allocs.store(false, std::memory_order_relaxed);
    const size_t allocs = g_alloc_count.load(std::memory_order_relaxed);
    std::printf("steady-state 10 frames heap allocations: %zu\n", allocs);
    CHECK(allocs == 0u);
#else
    std::printf("steady-state alloc counter skipped under ASan build\n");
#endif
}

void testAllMaterialsAndImageIdPreservation() {
    DisplayListV2 list;
    DrawListEmitterV2 emit(list);

    const DongGradientStopV2 stops[2] = {
        {{1.0f, 0.0f, 0.0f, 1.0f}, 0.0f, {0.0f, 0.0f, 0.0f}},
        {{0.0f, 0.0f, 1.0f, 1.0f}, 1.0f, {0.0f, 0.0f, 0.0f}},
    };
    const DongNineSliceParamsV2 ns{
        {0.1f, 0.2f, 0.3f, 0.4f},
        {8.0f, 10.0f, 12.0f, 14.0f},
    };
    emit.emitRadialGradient(RectF{0.0f, 0.0f, 50.0f, 50.0f}, CornerRadiiV2{},
                            0.5f, 0.5f, 0.5f, 0.5f, stops, 2u, kItemFlagRepeating);
    emit.emitConicGradient(RectF{60.0f, 0.0f, 50.0f, 50.0f}, CornerRadiiV2{},
                           0.75f, 0.5f, 0.5f, stops, 2u, kItemFlagGradStopStraight);
    emit.emitNineSlice(RectF{120.0f, 0.0f, 80.0f, 60.0f}, 11u,
                       UvRectV2{0.1f, 0.2f, 0.9f, 0.8f}, ns);
    // Different non-zero image_id must split batch!
    emit.emitImage(RectF{210.0f, 0.0f, 40.0f, 40.0f}, 22u,
                   UvRectV2{0.0f, 0.0f, 0.5f, 0.5f});

    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 stream;
    compiler.compile(list, stream);

    CHECK(stream.commands.size() == 2u);
    CHECK(stream.commands[0].resource_id == 11u);
    CHECK(stream.commands[0].count == 3u);
    CHECK(stream.commands[1].resource_id == 22u);
    CHECK(stream.commands[1].count == 1u);
    CHECK(stream.nine_slices.size() == 1u);
    CHECK_NEAR(stream.nine_slices[0].border_px[3], 14.0f);
    CHECK((stream.uber_instances[0].flags & DONG_UBER_FLAG_REPEATING) != 0u);
    CHECK((stream.uber_instances[1].flags & DONG_UBER_FLAG_GRAD_STOP_STRAIGHT) != 0u);
    CHECK_NEAR(stream.uber_instances[2].uv_or_grad[2], 0.9f);
    CHECK_NEAR(stream.uber_instances[3].uv_or_grad[2], 0.5f);
}

void testPushLayerTightBoundsAndEllipticalClipFlag() {
    DisplayListV2 list;
    DrawListEmitterV2 emit(list);

    const uint16_t slot = list.addScrollSlot(5.0f, -10.0f);
    emit.pushClipRoundedRect(RectF{0.0f, 0.0f, 200.0f, 100.0f},
                             CornerRadiiV2{20.0f, 20.0f, 20.0f, 20.0f},
                             kItemFlagEllipticalRadii);
    emit.pushScrollSlot(slot);
    emit.pushLayer(99ull, 0.75f, nullptr, RectF{20.0f, 30.0f, 120.0f, 50.0f});
    emit.emitRect(RectF{25.0f, 35.0f, 40.0f, 20.0f}, packRgba8Premul(255, 0, 0, 255));
    DongSlugGlyphInstanceV2 g = makeGlyph(25.0f, 35.0f, 10.0f, 16.0f, 0xFFFFFFFFu);
    emit.emitGlyphRun(RectF{25.0f, 35.0f, 10.0f, 16.0f}, 1u, &g, 1u);
    emit.popLayer();
    emit.popScrollSlot();
    emit.popClip();

    RenderBatchCompilerV2 compiler;
    GPUCommandStreamV2 stream;
    BatchCompilerOptionsV2 opts{};
    opts.emit_scissor_commands = true;
    compiler.compile(list, stream, opts);

    CHECK(stream.clips.size() == 1u);
    CHECK(stream.clip_flags.size() == 1u);
    if (!stream.clip_flags.empty()) {
        CHECK((stream.clip_flags[0] & kItemFlagEllipticalRadii) != 0u);
    }

    bool found_layer_bounds = false;
    bool found_scissor_ellip = false;
    for (const auto& cmd : stream.commands) {
        if (cmd.kind == GPUCommandKindV2::PushScissor &&
            (cmd.flags & kItemFlagEllipticalRadii) != 0u) {
            found_scissor_ellip = true;
        }
        if (cmd.kind == GPUCommandKindV2::BeginLayer && cmd.data.layer.layer_id == 99ull) {
            const uint32_t lb_idx = cmd.data.layer.pad;
            CHECK(lb_idx >= 1u && lb_idx <= stream.layer_bounds.size());
            if (lb_idx >= 1u && lb_idx <= stream.layer_bounds.size()) {
                const RectF& b = stream.layer_bounds[lb_idx - 1u];
                CHECK_NEAR(b.x, 25.0f);
                CHECK_NEAR(b.y, 20.0f);
                CHECK_NEAR(b.w, 120.0f);
                CHECK_NEAR(b.h, 50.0f);
                found_layer_bounds = true;
            }
        }
    }
    CHECK(found_scissor_ellip);
    CHECK(found_layer_bounds);
}

} // namespace

int main() {
    std::printf("sizeof(DisplayItemV2)=%zu align=%zu sizeof(GPUCommandV2)=%zu align=%zu\n",
                sizeof(DisplayItemV2), alignof(DisplayItemV2),
                sizeof(GPUCommandV2), alignof(GPUCommandV2));

    testGameUi2Batching();
    testOverlapOrderAndShadowExpansion();
    testExternalScrollSlotInjectionAndClipCulling();
    testLayerIsolationAndHostViewAndSteadyStateZeroAllocs();
    testAllMaterialsAndImageIdPreservation();
    testPushLayerTightBoundsAndEllipticalClipFlag();

    if (g_failures == 0) {
        std::printf("PASS: all render_ir_v2 tests succeeded\n");
        return 0;
    }
    std::fprintf(stderr, "FAILED: %d assertion(s)\n", g_failures);
    return 1;
}
