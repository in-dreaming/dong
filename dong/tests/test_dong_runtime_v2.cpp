#include "../deps/taffy_ffi/include/dong_taffy.h"
#include "../include/dong_dom_abi.h"
#include "../include/dong_tsfg_abi.h"
#include "../src/core/dong_runtime_v2.hpp"
#include "../src/render/render_ir_v2.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(expr)                                                               \
    do {                                                                          \
        if (!(expr)) {                                                            \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #expr);\
            return 1;                                                             \
        }                                                                         \
    } while (0)

static DongStringView sv(const char* s) {
    return DongStringView{s, std::strlen(s)};
}

static bool near(float a, float b, float eps = 0.5f) {
    return std::fabs(a - b) <= eps;
}

static int test_abi_contract_hash() {
    CHECK(dong_tsfg_get_abi_version() == DONG_TSFG_ABI_VERSION);
    CHECK(dong_tsfg_get_abi_hash() == DONG_TSFG_ABI_SCHEMA_HASH);
    CHECK(dong_tsfg_verify_abi(DONG_TSFG_ABI_VERSION, DONG_TSFG_ABI_SCHEMA_HASH) == DONG_RESULT_OK);
    CHECK(dong_tsfg_verify_abi(999u, DONG_TSFG_ABI_SCHEMA_HASH) == DONG_RESULT_ERR_VERSION_MISMATCH);
    CHECK(dong_tsfg_verify_abi(DONG_TSFG_ABI_VERSION, 0x1234ull) == DONG_RESULT_ERR_ABI_HASH_MISMATCH);
    return 0;
}

static void fakeMeasureText(void* user_data,
                            DongView* /*view*/,
                            DongNodeHandle /*node*/,
                            float known_w,
                            float /*known_h*/,
                            float avail_w,
                            float /*avail_h*/,
                            uint32_t w_kind,
                            uint32_t /*h_kind*/,
                            float* out_w,
                            float* out_h) {
    int* calls = static_cast<int*>(user_data);
    if (calls) ++(*calls);
    float w = !std::isnan(known_w) ? known_w
            : (w_kind == DONG_TAFFY_AVAILABLE_DEFINITE ? avail_w : 200.0f);
    if (w <= 0.0f) w = 100.0f;
    // Wrap 400px of text into lines of width w (20px line height)
    const float lines = std::ceil(400.0f / w);
    *out_w = w;
    *out_h = lines * 20.0f;
}

static int test_html_css_grid_flex_taffy_layout() {
    DongView* view = dong_view_v2_create(800, 600);
    CHECK(view != nullptr);

    int measure_calls = 0;
    CHECK(dong_view_v2_set_measure_callback(view, &fakeMeasureText, &measure_calls) == DONG_RESULT_OK);

    const char* html = R"(<!DOCTYPE html>
<html>
<head>
  <style>
    * { box-sizing: border-box; }
    body { margin: 0; padding: 10px; width: 420px; display: flex; flex-direction: column; gap: 10px; }
    #grid {
      display: grid;
      grid-template-columns: 100px 1fr 1fr;
      gap: 10px;
      width: 400px;
    }
    .cell { height: 40px; background-color: #334455; }
    #span2 { grid-column: 2 / span 2; background-color: #ff4422; }
    #wrapped { grid-column: 1 / span 2; }
    #flexrow { display: flex; flex-direction: row; gap: 8px; width: 400px; height: 50px; }
    .grow { flex-grow: 1; }
    #sibling { height: 30px; }
  </style>
</head>
<body>
  <div id="grid">
    <div id="c1" class="cell"></div>
    <div id="span2" class="cell"></div>
    <div id="wrapped">hello wrapping text inside grid</div>
  </div>
  <div id="flexrow">
    <div id="f1" class="grow"></div>
    <div id="f2" class="grow"></div>
  </div>
  <div id="sibling"></div>
</body>
</html>)";

    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    DongNodeHandle grid{}, c1{}, span2{}, wrapped{}, flexrow{}, f1{}, f2{}, sibling{};
    CHECK(dong_dom_query_id_str(view, sv("grid"), &grid) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("c1"), &c1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("span2"), &span2) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("wrapped"), &wrapped) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("flexrow"), &flexrow) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("f1"), &f1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("f2"), &f2) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("sibling"), &sibling) == DONG_RESULT_OK);

    DongTaffyLayout l_grid{}, l_c1{}, l_span2{}, l_wrapped{}, l_flex{}, l_f1{}, l_f2{}, l_sib{};
    CHECK(dong_view_v2_get_layout(view, grid, &l_grid) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, c1, &l_c1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, span2, &l_span2) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, wrapped, &l_wrapped) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, flexrow, &l_flex) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, f1, &l_f1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, f2, &l_f2) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, sibling, &l_sib) == DONG_RESULT_OK);

    std::printf("Layout actual: grid=%.1fx%.1f c1=%.1fx%.1f span2=(%.1f,%.1f %.1fx%.1f) wrapped=(%.1f,%.1f %.1fx%.1f) flex=(%.1f,%.1f %.1fx%.1f) f1.w=%.1f f2.x=%.1f sib.y=%.1f (measure_calls=%d)\n",
                l_grid.size.width, l_grid.size.height,
                l_c1.size.width, l_c1.size.height,
                l_span2.location.x, l_span2.location.y, l_span2.size.width, l_span2.size.height,
                l_wrapped.location.x, l_wrapped.location.y, l_wrapped.size.width, l_wrapped.size.height,
                l_flex.location.x, l_flex.location.y, l_flex.size.width, l_flex.size.height,
                l_f1.size.width, l_f2.location.x, l_sib.location.y, measure_calls);

    // 400 - 100 - 2*10 = 280 -> each 1fr track = 140px
    // span2 covers col 2 + gap 10 + col 3 = 290px at x = 110
    CHECK(near(l_c1.size.width, 100.0f));
    CHECK(near(l_span2.location.x, 110.0f));
    CHECK(near(l_span2.size.width, 290.0f));

    // wrapped spans col1(100) + gap(10) + col2(140) = 250px -> ceil(400/250)=2 lines * 20 = 40px
    CHECK(measure_calls > 0);
    CHECK(near(l_wrapped.size.width, 250.0f));
    CHECK(near(l_wrapped.size.height, 40.0f));

    // Grid auto height = row1(40) + gap(10) + row2(40) = 90px; pushes flexrow to y=110 (pad 10 + 90 + gap 10)
    CHECK(near(l_grid.size.height, 90.0f));
    CHECK(near(l_flex.location.y, 110.0f));

    // Flex grow splits 400 - 8 = 392 into two 196px columns
    CHECK(near(l_f1.size.width, 196.0f));
    CHECK(near(l_f2.size.width, 196.0f));
    CHECK(near(l_f2.location.x, 204.0f));

    // Sibling pushed below flexrow: 110 + 50 + 10 = 170
    CHECK(near(l_sib.location.y, 170.0f));

    std::printf("Layout verified: c1.w=%.1f span2.x=%.1f/w=%.1f wrapped=%.1fx%.1f grid.h=%.1f flex.y=%.1f f1.w=%.1f sib.y=%.1f (measure_calls=%d)\n",
                l_c1.size.width, l_span2.location.x, l_span2.size.width,
                l_wrapped.size.width, l_wrapped.size.height, l_grid.size.height,
                l_flex.location.y, l_f1.size.width, l_sib.location.y, measure_calls);

    dong_view_v2_destroy(view);
    return 0;
}

static int test_batch_mutations_and_stale_handles() {
    DongView* view = dong_view_v2_create(640, 480);
    CHECK(view != nullptr);
    CHECK(dong_view_v2_load_html(view, sv("<html><body><div id='host'></div></body></html>")) == DONG_RESULT_OK);

    DongNodeHandle host{};
    CHECK(dong_dom_query_id_str(view, sv("host"), &host) == DONG_RESULT_OK);

    DongAtomId tag_div{}, cls_card{}, cls_lit{}, attr_id{};
    CHECK(dong_atom_intern(view, sv("div"), &tag_div) == DONG_RESULT_OK);
    CHECK(dong_atom_intern(view, sv("card"), &cls_card) == DONG_RESULT_OK);
    CHECK(dong_atom_intern(view, sv("lit"), &cls_lit) == DONG_RESULT_OK);
    CHECK(dong_atom_intern(view, sv("id"), &attr_id) == DONG_RESULT_OK);

    const char* str_arena = "card1Hello Batch";
    const DongAtomId atom_arena[2] = {cls_card, cls_lit};
    DongNodeHandle created[2]{};

    DongDomMutation muts[8]{};
    // 0: create element -> slot 0 under host
    muts[0].op = DONG_MUT_CREATE_ELEMENT;
    muts[0].atom = tag_div;
    muts[0].target = host;
    muts[0].node = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    // 1: set id="card1"
    muts[1].op = DONG_MUT_SET_ATTR;
    muts[1].atom = attr_id;
    muts[1].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[1].payload.slice = DongDomSlice32{0, 5};
    // 2: width = 120px
    muts[2].op = DONG_MUT_STYLE_SET_PX;
    muts[2].prop_id = DONG_PROP_WIDTH;
    muts[2].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[2].payload.f32 = 120.0f;
    // 3: height = 48px
    muts[3].op = DONG_MUT_STYLE_SET_PX;
    muts[3].prop_id = DONG_PROP_HEIGHT;
    muts[3].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[3].payload.f32 = 48.0f;
    // 4: bg color RGBA8
    muts[4].op = DONG_MUT_STYLE_SET_COLOR_RGBA8;
    muts[4].prop_id = DONG_PROP_BACKGROUND_COLOR;
    muts[4].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[4].payload.u32 = DONG_RGBA8(0x12, 0x34, 0x56, 0xFF);
    // 5: display = flex
    muts[5].op = DONG_MUT_STYLE_SET_ENUM;
    muts[5].prop_id = DONG_PROP_DISPLAY;
    muts[5].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[5].payload.u32 = DONG_DISPLAY_FLEX;
    // 6: class atoms
    muts[6].op = DONG_MUT_STYLE_SET_CLASS_ATOMS;
    muts[6].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[6].payload.slice = DongDomSlice32{0, 2};
    // 7: create text "Hello Batch" under slot 0 -> slot 1
    muts[7].op = DONG_MUT_CREATE_TEXT;
    muts[7].target = DongNodeHandle{0, DONG_NODE_HANDLE_TEMP_GEN};
    muts[7].node = DongNodeHandle{1, DONG_NODE_HANDLE_TEMP_GEN};
    muts[7].payload.slice = DongDomSlice32{5, 11};

    DongDomMutationBatch batch{};
    batch.mutations = DongReadSpan_DomMutation{muts, 8};
    batch.string_data = DongReadSpan_u8{reinterpret_cast<const uint8_t*>(str_arena), std::strlen(str_arena)};
    batch.atom_data = DongReadSpan_AtomId{atom_arena, 2};
    batch.out_handles = DongSpan_NodeHandle{created, 2};

    uint32_t failed = 999;
    CHECK(dong_dom_apply_mutations(view, &batch, &failed) == DONG_RESULT_OK);
    CHECK(dong_dom_is_alive(view, created[0]) == DONG_TRUE);
    CHECK(dong_dom_is_alive(view, created[1]) == DONG_TRUE);

    DongNodeHandle found{};
    CHECK(dong_dom_query_id_str(view, sv("card1"), &found) == DONG_RESULT_OK);
    CHECK(found.index == created[0].index && found.generation == created[0].generation);

    DongStringView tv{};
    CHECK(dong_dom_get_text(view, created[1], &tv) == DONG_RESULT_OK);
    CHECK(std::string_view(tv.ptr, tv.len) == "Hello Batch");

    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    DongTaffyLayout lc{};
    CHECK(dong_view_v2_get_layout(view, created[0], &lc) == DONG_RESULT_OK);
    CHECK(near(lc.size.width, 120.0f) && near(lc.size.height, 48.0f));

    // Verify fast-path style values landed on ComputedStyleCore
    const auto* st = view->impl.styleFor(created[0]);
    CHECK(st != nullptr);
    CHECK(st->display == DONG_DISPLAY_FLEX);
    CHECK(st->background_color.rgba8 == DONG_RGBA8(0x12, 0x34, 0x56, 0xFF));
    CHECK(view->impl.arena().hasClass(created[0], cls_card));
    CHECK(view->impl.arena().hasClass(created[0], cls_lit));

    // Unlink via dong_dom_remove then destroy via dong_dom_destroy_node -> stale handle rejected
    CHECK(dong_dom_remove(view, created[0]) == DONG_RESULT_OK);
    DongNodeHandle par{};
    CHECK(dong_dom_get_parent(view, created[0], &par) == DONG_RESULT_OK && par.index == 0);
    const DongNodeHandle stale = created[0];
    CHECK(dong_dom_destroy_node(view, stale) == DONG_RESULT_OK);
    CHECK(dong_dom_is_alive(view, stale) == DONG_FALSE);
    CHECK(dong_style_set_px(view, stale, DONG_PROP_WIDTH, 10.0f) == DONG_RESULT_ERR_STALE_HANDLE);
    CHECK(dong_dom_append_child(view, host, stale) == DONG_RESULT_ERR_STALE_HANDLE);

    // Slot reuse keeps stale handle rejected
    DongNodeHandle replacement{};
    CHECK(dong_dom_create_element(view, tag_div, &replacement) == DONG_RESULT_OK);
    CHECK(dong_dom_is_alive(view, replacement) == DONG_TRUE);
    CHECK(dong_dom_is_alive(view, stale) == DONG_FALSE);

    dong_view_v2_destroy(view);
    return 0;
}

struct EventLog {
    struct Entry {
        DongNodeHandle current;
        DongEventPhase phase;
        DongUiEventKind kind;
    };
    std::vector<Entry> entries;
    bool stop_at_target = false;
};

static uint8_t onEvent(void* ud, DongView* /*view*/, const DongUiEvent* evt) {
    auto* log = static_cast<EventLog*>(ud);
    log->entries.push_back(EventLog::Entry{evt->current_target, evt->phase, evt->kind});
    if (log->stop_at_target && evt->phase == DONG_EVT_PHASE_AT_TARGET) {
        return DONG_EVT_ACTION_STOP_PROPAGATION | DONG_EVT_ACTION_PREVENT_DEFAULT;
    }
    return DONG_EVT_ACTION_NONE;
}

static int test_single_pass_events_and_view_isolation() {
    DongView* v1 = dong_view_v2_create(800, 600);
    DongView* v2 = dong_view_v2_create(800, 600);
    CHECK(v1 && v2);

    const char* html = R"(<html><body>
      <div id="parent"><button id="btn">OK</button></div>
      <dialog id="dlg"><button id="dlg_btn">Inside</button></dialog>
    </body></html>)";
    CHECK(dong_view_v2_load_html(v1, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_load_html(v2, sv(html)) == DONG_RESULT_OK);

    DongNodeHandle p1{}, b1{}, d1{}, db1{};
    DongNodeHandle p2{}, b2{};
    CHECK(dong_dom_query_id_str(v1, sv("parent"), &p1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(v1, sv("btn"), &b1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(v1, sv("dlg"), &d1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(v1, sv("dlg_btn"), &db1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(v2, sv("parent"), &p2) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(v2, sv("btn"), &b2) == DONG_RESULT_OK);

    EventLog log1, log2;
    dong_event_set_callback(v1, &onEvent, &log1);
    dong_event_set_callback(v2, &onEvent, &log2);

    uint64_t l_cap = 0, l_bub = 0, l_tgt = 0, l_v2 = 0;
    CHECK(dong_event_listen(v1, p1, DONG_EVT_CLICK, DONG_EVT_MASK_CAPTURE, &l_cap) == DONG_RESULT_OK);
    CHECK(dong_event_listen(v1, b1, DONG_EVT_CLICK, DONG_EVT_MASK_TARGET, &l_tgt) == DONG_RESULT_OK);
    CHECK(dong_event_listen(v1, p1, DONG_EVT_CLICK, DONG_EVT_MASK_BUBBLE, &l_bub) == DONG_RESULT_OK);
    CHECK(dong_event_listen(v2, p2, DONG_EVT_CLICK, DONG_EVT_MASK_BUBBLE, &l_v2) == DONG_RESULT_OK);

    DongUiEvent click{};
    click.kind = DONG_EVT_CLICK;
    click.flags = DONG_EVT_FLAG_TRUSTED | DONG_EVT_FLAG_BUBBLES;
    click.target = b1;
    click.key_code = DONG_KEY_ENTER;

    // Single-pass: Capture(parent) -> Target(btn) -> Bubble(parent) — parent fires ONCE per phase!
    uint8_t actions = 0;
    CHECK(dong_event_dispatch(v1, &click, &actions) == DONG_RESULT_OK);
    CHECK(log1.entries.size() == 3);
    CHECK(log1.entries[0].current.index == p1.index && log1.entries[0].phase == DONG_EVT_PHASE_CAPTURING);
    CHECK(log1.entries[1].current.index == b1.index && log1.entries[1].phase == DONG_EVT_PHASE_AT_TARGET);
    CHECK(log1.entries[2].current.index == p1.index && log1.entries[2].phase == DONG_EVT_PHASE_BUBBLING);

    // stopPropagation halts bubbling
    log1.entries.clear();
    log1.stop_at_target = true;
    CHECK(dong_event_dispatch(v1, &click, &actions) == DONG_RESULT_OK);
    CHECK(log1.entries.size() == 2);
    CHECK((actions & DONG_EVT_ACTION_STOP_PROPAGATION) != 0);
    CHECK((actions & DONG_EVT_ACTION_PREVENT_DEFAULT) != 0);
    log1.stop_at_target = false;

    // Modal dialog in v1 blocks b1 and allows db1, WITHOUT affecting v2!
    CHECK(dong_view_v2_set_modal_dialog(v1, d1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_set_focus(v1, b1) == DONG_RESULT_ERR_READ_ONLY);
    CHECK(dong_view_v2_set_focus(v1, db1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_set_focus(v2, b2) == DONG_RESULT_OK); // v2 completely unaffected!
    CHECK(log2.entries.size() == 1 && log2.entries[0].kind == DONG_EVT_FOCUS);
    log2.entries.clear();

    log1.entries.clear();
    CHECK(dong_event_dispatch(v1, &click, &actions) == DONG_RESULT_OK);
    CHECK(log1.entries.empty()); // b1 blocked by v1's modal dialog

    DongUiEvent click_v2 = click;
    click_v2.target = b2;
    CHECK(dong_event_dispatch(v2, &click_v2, &actions) == DONG_RESULT_OK);
    CHECK(log2.entries.size() == 1); // parent in v2 fires ONCE (bubble)
    CHECK(log2.entries[0].current.index == p2.index && log2.entries[0].phase == DONG_EVT_PHASE_BUBBLING);

    // Event polling when no callback is attached
    dong_event_set_callback(v2, nullptr, nullptr);
    CHECK(dong_event_dispatch(v2, &click_v2, &actions) == DONG_RESULT_OK);
    DongUiEvent polled[4]{};
    uint32_t polled_cnt = 0;
    CHECK(dong_event_poll(v2, DongSpan_UiEvent{polled, 4}, &polled_cnt) == DONG_RESULT_OK);
    CHECK(polled_cnt == 1 && polled[0].kind == DONG_EVT_CLICK && polled[0].current_target.index == p2.index);

    dong_view_v2_destroy(v1);
    dong_view_v2_destroy(v2);
    return 0;
}

static int test_scene_and_direct_draw_and_isolation() {
    DongView* v1 = dong_view_v2_create(800, 600);
    DongView* v2 = dong_view_v2_create(800, 600);
    CHECK(v1 && v2);

    DongSceneNodeHandle sn1{}, sn2{};
    CHECK(dong_scene_create_node(v1, DONG_SCENE_NODE_HANDLE_INVALID, &sn1) == DONG_RESULT_OK);
    CHECK(dong_scene_set_f32(v1, sn1, DONG_SCENE_PROP_X, 42.0f) == DONG_RESULT_OK);
    CHECK(dong_scene_set_color(v1, sn1, DONG_SCENE_PROP_BACKGROUND_COLOR, DONG_RGBA8(0xAA, 0xBB, 0xCC, 0xFF)) == DONG_RESULT_OK);
    CHECK(dong_scene_set_text(v1, sn1, DONG_SCENE_PROP_NAME, sv("hp_bar")) == DONG_RESULT_OK);
    CHECK(dong_scene_set_text(v1, sn1, DONG_SCENE_PROP_TEXT, sv("100/100")) == DONG_RESULT_OK);
    CHECK(dong_scene_set_bool(v1, sn1, DONG_SCENE_PROP_VISIBLE, DONG_TRUE) == DONG_RESULT_OK);

    DongSceneNodeHandle found{};
    CHECK(dong_scene_find_by_name(v1, sv("hp_bar"), &found) == DONG_RESULT_OK);
    CHECK(found.index == sn1.index && found.generation == sn1.generation);
    CHECK(dong_scene_find_by_name(v2, sv("hp_bar"), &found) == DONG_RESULT_ERR_NOT_FOUND); // Isolated!

    CHECK(dong_scene_destroy_node(v1, sn1) == DONG_RESULT_OK);
    CHECK(dong_scene_set_f32(v1, sn1, DONG_SCENE_PROP_X, 1.0f) == DONG_RESULT_ERR_STALE_HANDLE);
    CHECK(dong_scene_create_node(v1, DONG_SCENE_NODE_HANDLE_INVALID, &sn2) == DONG_RESULT_OK);
    CHECK(sn2.generation != sn1.generation);

    // DirectDraw quad streaming (simulate 500 ECS damage-number quads)
    std::vector<DongQuadInstance> quads(500);
    for (size_t i = 0; i < quads.size(); ++i) {
        quads[i].rect[0] = static_cast<float>(i % 50) * 16.0f;
        quads[i].rect[1] = static_cast<float>(i / 50) * 24.0f;
        quads[i].rect[2] = 14.0f;
        quads[i].rect[3] = 20.0f;
        quads[i].color = DONG_RGBA8(0xFF, 0xCC, 0x00, 0xFF);
        quads[i].material = DONG_QUAD_MAT_ROUNDED;
    }
    CHECK(dong_direct_draw_quads(v1, DongReadSpan_QuadInstance{quads.data(), quads.size()}) == DONG_RESULT_OK);
    CHECK(dong_direct_draw_quads_layered(v1, 10, 3, DongReadSpan_QuadInstance{quads.data(), 10}) == DONG_RESULT_OK);
    CHECK(v1->impl.directDrawQuadBuffer().size() == 510);
    CHECK(v1->impl.directDrawBatches().size() == 2);
    CHECK(v2->impl.directDrawQuadBuffer().empty()); // Isolated!

    CHECK(dong_direct_draw_clear(v1) == DONG_RESULT_OK);
    CHECK(v1->impl.directDrawQuadBuffer().empty());

    // Quick compile/link check of RenderBatchCompilerV2 from render_ir_v2.hpp
    dong::render::v2::DisplayListV2 dl;
    dong::render::v2::DrawListEmitterV2 emitter(dl);
    emitter.emitRect(dong::render::v2::RectF{0, 0, 100, 40}, DONG_RGBA8(255, 0, 0, 255));
    dong::render::v2::RenderBatchCompilerV2 compiler;
    dong::render::v2::GPUCommandStreamV2 stream;
    compiler.compile(dl, stream);
    CHECK(!stream.commands.empty());

    dong_view_v2_destroy(v1);
    dong_view_v2_destroy(v2);
    return 0;
}

int main() {
    if (test_abi_contract_hash() != 0) return 1;
    if (test_html_css_grid_flex_taffy_layout() != 0) return 1;
    if (test_batch_mutations_and_stale_handles() != 0) return 1;
    if (test_single_pass_events_and_view_isolation() != 0) return 1;
    if (test_scene_and_direct_draw_and_isolation() != 0) return 1;
    std::printf("ALL test_dong_runtime_v2 CHECKS PASSED\n");
    return 0;
}
