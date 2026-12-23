#include "../deps/taffy_ffi/include/dong_taffy.h"
#include "../include/dong_dom_abi.h"
#include "../include/dong_platform.h"
#include "../include/dong_script_v2.h"
#include "../include/dong_tsfg_abi.h"
#include "../src/core/dong_runtime_v2.hpp"
#include "../src/render/render_ir_v2.hpp"
#if __has_include("tsfg_runtime.h")
#include "../src/script/tsfg_script_engine_v2.hpp"
#define DONG_TEST_HAS_TSFG_ENGINE 1
#else
#define DONG_TEST_HAS_TSFG_ENGINE 0
#endif

extern "C" {
DONG_API DongResult dong_dom_get_last_child(const DongView* view,
                                            DongNodeHandle node,
                                            DongNodeHandle* out_child);
DONG_API DongResult dong_dom_get_prev_sibling(const DongView* view,
                                              DongNodeHandle node,
                                              DongNodeHandle* out_sibling);
}

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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

struct PerNodeMeasureLog {
    int total_calls = 0;
    std::vector<uint32_t> measured_slots;
};

static void recordMeasureByNode(void* user_data,
                                DongView* view,
                                DongNodeHandle node,
                                float known_w,
                                float known_h,
                                float avail_w,
                                float avail_h,
                                uint32_t w_kind,
                                uint32_t h_kind,
                                float* out_w,
                                float* out_h) {
    auto* log = static_cast<PerNodeMeasureLog*>(user_data);
    if (log) {
        ++log->total_calls;
        log->measured_slots.push_back(node.index);
    }
    int dummy = 0;
    fakeMeasureText(&dummy, view, node, known_w, known_h, avail_w, avail_h, w_kind, h_kind, out_w, out_h);
}

static int test_w2_incremental_dirty_pipeline_and_persistent_taffy() {
    DongView* view = dong_view_v2_create(800, 600);
    CHECK(view != nullptr);

    PerNodeMeasureLog mlog{};
    CHECK(dong_view_v2_set_measure_callback(view, &recordMeasureByNode, &mlog) == DONG_RESULT_OK);

    const char* html = R"(<html><head><style>
      body { margin: 0; display: flex; flex-direction: column; }
      .card { width: 120px; height: 40px; background-color: #202020; }
      .card:hover { background-color: #4080ff; }
    </style></head><body>
      <div id="c1" class="card">text one</div>
      <div id="c2" class="card">text two</div>
      <div id="c3" class="card">text three</div>
      <div id="dyn"><span id="inner_btn">inner</span></div>
    </body></html>)";

    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    DongNodeHandle c1{}, c2{}, c3{}, dyn{}, inner_btn{};
    CHECK(dong_dom_query_id_str(view, sv("c1"), &c1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("c2"), &c2) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("c3"), &c3) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("dyn"), &dyn) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("inner_btn"), &inner_btn) == DONG_RESULT_OK);

    const DongTaffyNode tn_c1_before = view->impl.taffyNodeFor(c1);
    const DongTaffyNode tn_c2_before = view->impl.taffyNodeFor(c2);
    const DongTaffyNode tn_c3_before = view->impl.taffyNodeFor(c3);
    CHECK(tn_c1_before != DONG_TAFFY_INVALID_NODE);
    CHECK(tn_c2_before != DONG_TAFFY_INVALID_NODE);
    CHECK(tn_c3_before != DONG_TAFFY_INVALID_NODE);
    const uint32_t taffy_count_initial = static_cast<uint32_t>(dong_taffy_total_node_count(view->impl.taffyTree()));
    CHECK(taffy_count_initial > 0u);

    // 1. Hovering c2 then moving to sibling c3: raw sendMouseMove must NOT run computeLayout(),
    //    LCA hover skips html/body/c1/dyn/inner_btn (recalculating only c2 & c3 = 2 nodes!),
    //    and a single-node paint style mutation recalculates ONLY 1 node without dirtying layout!
    const uint32_t passes_before_hover = view->impl.layoutPassCount();
    mlog.total_calls = 0;
    mlog.measured_slots.clear();
    CHECK(dong_view_v2_send_mouse_move(view, 20, 55) == DONG_RESULT_OK); // enter html -> body -> c2 (3 nodes)
    CHECK(view->impl.layoutPassCount() == passes_before_hover);
    CHECK(mlog.total_calls == 0);
    CHECK(view->impl.recomputeStyles() == DONG_RESULT_OK);
    CHECK(view->impl.lastStyleRecalcCount() == 3u);
    CHECK(!view->impl.isLayoutDirty());
    CHECK(view->impl.styleFor(c2)->background_color.rgba8 == DONG_RGBA8(0x40, 0x80, 0xFF, 0xFF));

    // Move from c2 to sibling c3: LCA is body, so ONLY c2 and c3 (2 nodes!) are recalculated!
    CHECK(dong_view_v2_send_mouse_move(view, 20, 95) == DONG_RESULT_OK);
    CHECK(view->impl.layoutPassCount() == passes_before_hover);
    CHECK(view->impl.recomputeStyles() == DONG_RESULT_OK);
    CHECK(view->impl.lastStyleRecalcCount() == 2u);
    CHECK(!view->impl.isLayoutDirty());
    CHECK(view->impl.styleFor(c3)->background_color.rgba8 == DONG_RGBA8(0x40, 0x80, 0xFF, 0xFF));

    // Single-node paint-only inline style mutation recalculates ONLY 1 node!
    CHECK(dong_style_set_color_rgba8(view, c1, DONG_PROP_BACKGROUND_COLOR, DONG_RGBA8(0x11, 0x99, 0x44, 0xFF)) == DONG_RESULT_OK);
    CHECK(view->impl.recomputeStyles() == DONG_RESULT_OK);
    CHECK(view->impl.lastStyleRecalcCount() == 1u);
    CHECK(!view->impl.isLayoutDirty());

    // Even calling dong_view_v2_layout after paint-only mutations skips Taffy recomputation!
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    CHECK(view->impl.layoutPassCount() == passes_before_hover);
    CHECK(mlog.total_calls == 0);

    // 2. Mutate width ONLY on c1: persistent Taffy nodes for c1/c2/c3 MUST be reused (not cleared!),
    //    and clean text leaves in c2/c3/dyn MUST NOT be re-measured!
    const DongNodeHandle c1_text = view->impl.arena().firstChild(c1);
    CHECK(dong_style_set_px(view, c1, DONG_PROP_WIDTH, 300.0f) == DONG_RESULT_OK);
    mlog.total_calls = 0;
    mlog.measured_slots.clear();
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    CHECK(view->impl.taffyNodeFor(c1) == tn_c1_before);
    CHECK(view->impl.taffyNodeFor(c2) == tn_c2_before);
    CHECK(view->impl.taffyNodeFor(c3) == tn_c3_before);
    CHECK(static_cast<uint32_t>(dong_taffy_total_node_count(view->impl.taffyTree())) == taffy_count_initial);
    for (uint32_t ms : mlog.measured_slots) {
        CHECK(ms == c1_text.index); // zero re-measurements on clean c2, c3, inner_btn!
    }
    DongTaffyLayout l_c1{};
    CHECK(dong_view_v2_get_layout(view, c1, &l_c1) == DONG_RESULT_OK);
    CHECK(near(l_c1.size.width, 300.0f));

    // 3. InlineStyleStore memory reclamation via unsetInlineStyle + style attr replacement + subtree destroy
    CHECK(dong_style_unset(view, c1, DONG_PROP_WIDTH) == DONG_RESULT_OK);
    CHECK(dong_style_unset(view, c1, DONG_PROP_BACKGROUND_COLOR) == DONG_RESULT_OK);
    CHECK(view->impl.inlineStyles().decls.empty());
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, c1, &l_c1) == DONG_RESULT_OK);
    CHECK(near(l_c1.size.width, 120.0f));

    // Register listener on inner_btn, then replace #dyn innerHTML with a fragment <style> rule,
    // then replace #dyn innerHTML again: listener on destroyed inner_btn MUST be erased, and
    // stale fragment <style> rules MUST be removed!
    uint64_t lid = 0;
    CHECK(dong_event_listen(view, inner_btn, DONG_EVT_CLICK, DONG_EVT_MASK_ALL, &lid) == DONG_RESULT_OK);
    CHECK(view->impl.listeners().size() == 1u);

    CHECK(view->impl.setInnerHtml(dyn, "<style>.card { height: 75px; }</style><span id='s2'>x</span>") == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    CHECK(view->impl.listeners().empty()); // destroyed inner_btn listener pruned!
    CHECK(dong_view_v2_get_layout(view, c2, &l_c1) == DONG_RESULT_OK);
    CHECK(near(l_c1.size.height, 75.0f));

    // Replace innerHTML without <style>: .card height MUST revert to 40px!
    CHECK(view->impl.setInnerHtml(dyn, "<span id='s3'>clean</span>") == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, c2, &l_c1) == DONG_RESULT_OK);
    CHECK(near(l_c1.size.height, 40.0f));

    // 4. sceneSetF32 MUST set view dirty flag!
    DongSceneNodeHandle sn{};
    CHECK(dong_scene_create_node(view, DONG_SCENE_NODE_HANDLE_INVALID, &sn) == DONG_RESULT_OK);
    view->impl.clearDirty();
    CHECK(dong_view_v2_is_dirty(view) == DONG_FALSE);
    CHECK(dong_scene_set_f32(view, sn, DONG_SCENE_PROP_X, 88.0f) == DONG_RESULT_OK);
    CHECK(dong_view_v2_is_dirty(view) == DONG_TRUE);

    dong_view_v2_destroy(view);
    return 0;
}

static int test_w2_position_fixed_under_scroll_and_clip() {
    DongView* view = dong_view_v2_create(800, 600);
    CHECK(view != nullptr);

    const char* html = R"(<html><head><style>
      body { margin: 0; height: 2000px; }
      #clip_scroller {
        width: 150px;
        height: 80px;
        overflow: scroll;
      }
      #tall_inner { height: 500px; }
      #hud_fixed {
        position: fixed;
        top: 20px;
        right: 30px;
        width: 100px;
        height: 40px;
        background-color: #ff2244;
      }
    </style></head><body>
      <div id="clip_scroller">
        <div id="tall_inner"></div>
        <div id="hud_fixed"></div>
      </div>
    </body></html>)";

    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    DongNodeHandle scroller{}, fixed_el{}, root{};
    CHECK(dong_dom_get_root(view, &root) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("clip_scroller"), &scroller) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("hud_fixed"), &fixed_el) == DONG_RESULT_OK);

    // Viewport is 800x600; right: 30px, width: 100px -> x = 670, y = 20
    const auto* fb = view->impl.absBoxFor(fixed_el);
    CHECK(fb != nullptr && fb->is_fixed == 1u);
    CHECK(near(fb->x, 670.0f) && near(fb->y, 20.0f));
    CHECK(near(fb->w, 100.0f) && near(fb->h, 40.0f));

    // Scroll BOTH root viewport and ancestor overflow:scroll container; fixed box & hitTest stay pinned!
    view->impl.setScrollOffset(root.index, 0.0f, 350.0f);
    view->impl.setScrollOffset(scroller.index, 0.0f, 220.0f);

    DongNodeHandle hit{};
    // (700, 35) is outside clip_scroller (0..150 x 0..80), yet hud_fixed is viewport-fixed so it MUST hit!
    CHECK(dong_view_v2_hit_test(view, 700, 35, DONG_FALSE, &hit) == DONG_RESULT_OK);
    CHECK(hit.index == fixed_el.index && hit.generation == fixed_el.generation);

    dong_view_v2_destroy(view);
    return 0;
}

static int test_w2_multispan_ifc_and_inline_block_baseline() {
    DongView* view = dong_view_v2_create(800, 600);
    CHECK(view != nullptr);

    const char* html = R"(<html><head><style>
      body { margin: 0; width: 500px; }
      #para { width: 160px; margin: 0; font-size: 16px; line-height: 20px; }
      #single_ib_wrap { width: 400px; }
      #chip { display: inline-block; padding: 4px 10px; font-size: 16px; line-height: 20px; }
      #ib_stack { display: inline-block; }
      .row_blk { width: 50px; height: 18px; }
      #mixed_line { width: 400px; font-size: 16px; line-height: 20px; }
      #badge { display: inline-block; width: 30px; height: 30px; }
    </style></head><body>
      <p id="para">Hello <b id="b_span">bold</b> <span id="tail_span">wrapping words inside paragraph</span></p>
      <div id="single_ib_wrap"><span id="chip">Chip</span></div>
      <div id="ib_stack_host"><div id="ib_stack"><div class="row_blk"></div><div class="row_blk"></div></div></div>
      <div id="mixed_line">Label <span id="badge"></span></div>
    </body></html>)";

    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    DongNodeHandle para{}, b_span{}, tail_span{}, chip{}, ib_stack{}, badge{};
    CHECK(dong_dom_query_id_str(view, sv("para"), &para) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("b_span"), &b_span) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("tail_span"), &tail_span) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("chip"), &chip) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("ib_stack"), &ib_stack) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("badge"), &badge) == DONG_RESULT_OK);

    // 1. Multi-span IFC: unified run with 4 text items ("Hello ", "bold", " ", "wrapping..."), wrapping to >= 2 lines inside 160px <p>
    const auto* run = view->impl.inlineRunFor(para);
    CHECK(run != nullptr);
    CHECK(run->items.size() == 4u);
    CHECK(run->combined_text == "Hello bold wrapping words inside paragraph");
    CHECK(view->impl.inlineRunFor(b_span) == run);
    CHECK(view->impl.inlineRunFor(tail_span) == run);

    DongTaffyLayout l_para{}, l_b{}, l_tail{};
    CHECK(dong_view_v2_get_layout(view, para, &l_para) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, b_span, &l_b) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, tail_span, &l_tail) == DONG_RESULT_OK);
    CHECK(l_para.size.height >= 40.0f); // wrapped across multiple 20px lines!
    // "bold" sits on line 1 to the right of "Hello " (location.x > 30, location.y == 0)
    CHECK(l_b.location.x > 25.0f && near(l_b.location.y, 0.0f));
    CHECK(l_tail.size.width > 0.0f && l_tail.size.height >= 20.0f);

    // 2. Single inline-block inside 400px BLOCK parent shrinks-to-fit (does NOT stretch to 400px!)
    DongTaffyLayout l_chip{};
    CHECK(dong_view_v2_get_layout(view, chip, &l_chip) == DONG_RESULT_OK);
    CHECK(l_chip.size.width > 20.0f && l_chip.size.width < 120.0f);

    // 3. Block children inside an inline-block stack vertically (50 x 36, not 100 x 18!)
    DongTaffyLayout l_stack{};
    CHECK(dong_view_v2_get_layout(view, ib_stack, &l_stack) == DONG_RESULT_OK);
    CHECK(near(l_stack.size.width, 50.0f) && near(l_stack.size.height, 36.0f));

    // 4. Empty 30px inline-block sharing a line with 20px-line-height text aligns its bottom edge
    //    to the text's alphabetic baseline (0.8 * 20 = 16px), so line height expands > 30px (~34px)!
    DongNodeHandle mixed_line{};
    CHECK(dong_dom_query_id_str(view, sv("mixed_line"), &mixed_line) == DONG_RESULT_OK);
    DongTaffyLayout l_mixed{};
    CHECK(dong_view_v2_get_layout(view, mixed_line, &l_mixed) == DONG_RESULT_OK);
    CHECK(l_mixed.size.height > 31.0f);

    dong_view_v2_destroy(view);
    return 0;
}

static int test_w2_grid_units_calc_percent_table_and_transforms() {
    DongView* view = dong_view_v2_create(1000, 500);
    CHECK(view != nullptr);

    const char* html = R"(<html><head><style>
      :root { font-size: 20px; --mid-track: 150px; }
      body { margin: 0; background-color: #ffffff; }
      @media (prefers-color-scheme: dark) {
        body { background-color: #101214; }
      }
      #g {
        display: grid;
        grid-template-columns: 5rem var(--mid-track) 20vw;
        width: 600px;
      }
      .gc { height: 24px; }
      #outer { width: 500px; }
      #auto_mid { padding: 0 20px; }
      #calc_child { width: calc(50% - 30px); height: 20px; }

      #tbl { border-collapse: collapse; }
      #tbl td { border: 2px solid #444; padding: 4px; height: 20px; }
      #cap { caption-side: bottom; height: 22px; }

      #rot_first {
        position: absolute; left: 100px; top: 100px; width: 40px; height: 40px;
        transform-origin: 50% 50%;
        transform: rotate(90deg) translate(80px, 0px);
      }
      #trans_first {
        position: absolute; left: 100px; top: 100px; width: 40px; height: 40px;
        transform-origin: 50% 50%;
        transform: translate(80px, 0px) rotate(90deg);
      }
    </style></head><body>
      <div id="g">
        <div id="g1" class="gc"></div>
        <div id="g2" class="gc"></div>
        <div id="g3" class="gc"></div>
      </div>
      <div id="outer"><div id="auto_mid"><div id="calc_child"></div></div></div>
      <table id="tbl">
        <caption id="cap">Table Caption</caption>
        <colgroup><col style="width: 120px"><col span="2" style="width: 80px"></colgroup>
        <tr><td id="td1">A</td><td id="td2">B</td><td id="td3">C</td></tr>
      </table>
      <div id="rot_first"></div>
      <div id="trans_first"></div>
    </body></html>)";

    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    // 1. Grid tracks: 5rem (5*20 = 100px), var(--mid-track) (150px), 20vw (0.20*1000 = 200px)
    DongNodeHandle g1{}, g2{}, g3{}, calc_child{};
    CHECK(dong_dom_query_id_str(view, sv("g1"), &g1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("g2"), &g2) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("g3"), &g3) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("calc_child"), &calc_child) == DONG_RESULT_OK);

    DongTaffyLayout lg1{}, lg2{}, lg3{}, lcalc{};
    CHECK(dong_view_v2_get_layout(view, g1, &lg1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, g2, &lg2) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, g3, &lg3) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, calc_child, &lcalc) == DONG_RESULT_OK);
    CHECK(near(lg1.size.width, 100.0f));
    CHECK(near(lg2.size.width, 150.0f));
    CHECK(near(lg3.size.width, 200.0f));

    // 2. % in calc() inside auto-width parent (#outer=500px, #auto_mid padding=20+20 -> content_w=460px)
    //    50% of 460 - 30 = 200px!
    CHECK(near(lcalc.size.width, 200.0f));

    // 3. <table> <colgroup>/<col>, bottom <caption>, and border-collapse: collapse interior deduplication
    DongNodeHandle cap{}, td1{}, td2{}, td3{};
    CHECK(dong_dom_query_id_str(view, sv("cap"), &cap) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("td1"), &td1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("td2"), &td2) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("td3"), &td3) == DONG_RESULT_OK);

    DongTaffyLayout lcap{}, ltd1{}, ltd2{}, ltd3{};
    CHECK(dong_view_v2_get_layout(view, cap, &lcap) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, td1, &ltd1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, td2, &ltd2) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_layout(view, td3, &ltd3) == DONG_RESULT_OK);
    CHECK(near(ltd1.size.width, 120.0f));
    CHECK(near(ltd2.size.width, 80.0f));
    CHECK(near(ltd3.size.width, 80.0f));
    // Caption spans all 3 columns (120 + 80 + 80 = 280px) and sits BELOW row 1 (caption-side: bottom)!
    CHECK(near(lcap.size.width, 280.0f));
    CHECK(lcap.location.y >= ltd1.size.height - 0.5f);
    // border-collapse: collapse deduplicated td2's left border (shared with td1's 2px right border -> 0px!)
    CHECK(near(ltd1.border.right, 2.0f));
    CHECK(near(ltd2.border.left, 0.0f));

    // 4. Hit-test transform composition order:
    //    Center of 40x40 box at (100, 100) is (120, 120).
    //    #rot_first: rotate(90deg) * translate(80, 0) moves center to (120, 200)!
    //    #trans_first: translate(80, 0) * rotate(90deg) moves center to (200, 120)!
    DongNodeHandle rot_first{}, trans_first{}, hit{};
    CHECK(dong_dom_query_id_str(view, sv("rot_first"), &rot_first) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("trans_first"), &trans_first) == DONG_RESULT_OK);
    CHECK(dong_view_v2_hit_test(view, 120, 200, DONG_FALSE, &hit) == DONG_RESULT_OK);
    CHECK(hit.index == rot_first.index);
    CHECK(dong_view_v2_hit_test(view, 200, 120, DONG_FALSE, &hit) == DONG_RESULT_OK);
    CHECK(hit.index == trans_first.index);

    // 5. Configurable prefers-color-scheme via dong_view_v2_set_color_scheme
    const DongNodeHandle body = view->impl.querySelector(DONG_NODE_HANDLE_INVALID, "body");
    CHECK(view->impl.styleFor(body)->background_color.rgba8 == DONG_RGBA8(0xFF, 0xFF, 0xFF, 0xFF));
    CHECK(dong_view_v2_set_color_scheme(view, 1u) == DONG_RESULT_OK);
    CHECK(view->impl.recomputeStyles() == DONG_RESULT_OK);
    CHECK(view->impl.styleFor(body)->background_color.rgba8 == DONG_RGBA8(0x10, 0x12, 0x14, 0xFF));

    dong_view_v2_destroy(view);
    return 0;
}

namespace {

struct TextFilterCtx {
    int blocked_digits = 0;
    int enter_events = 0;
    int leave_events = 0;
    int click_events = 0;
    bool block_before_input = false;
};

static uint8_t textAndHoverFilterCb(void* ud, DongView* /*view*/, const DongUiEvent* evt) {
    auto* ctx = static_cast<TextFilterCtx*>(ud);
    if (evt->kind == DONG_EVT_TEXT_INPUT) {
        if (evt->codepoint_or_id >= '0' && evt->codepoint_or_id <= '9') {
            ++ctx->blocked_digits;
            return DONG_EVT_ACTION_PREVENT_DEFAULT;
        }
    } else if (evt->kind == DONG_EVT_BEFORE_INPUT && ctx->block_before_input) {
        return DONG_EVT_ACTION_PREVENT_DEFAULT;
    } else if (evt->kind == DONG_EVT_MOUSE_ENTER) {
        ++ctx->enter_events;
    } else if (evt->kind == DONG_EVT_MOUSE_LEAVE) {
        ++ctx->leave_events;
    } else if (evt->kind == DONG_EVT_CLICK) {
        ++ctx->click_events;
    }
    return DONG_EVT_ACTION_NONE;
}

static int denyAllVfsExists(DongFileSystem* /*fs*/, const char* /*path*/) {
    return 0;
}

static DongFileSystemResult denyAllVfsReadAll(DongFileSystem* /*fs*/, const char* /*path*/, DongFileData* out_data) {
    if (out_data) {
        out_data->data = nullptr;
        out_data->size = 0;
    }
    return DONG_FS_ERR_NOT_FOUND;
}

static void denyAllVfsFree(DongFileSystem* /*fs*/, DongFileData* data) {
    if (data) {
        data->data = nullptr;
        data->size = 0;
    }
}

} // namespace

static int test_w2_forms_keyboard_spatial_nav_ime_and_strict_vfs() {
    DongView* view = dong_view_v2_create(800, 600);
    CHECK(view != nullptr);

    const char* html = R"(<html><head><style>
      body { margin: 0; padding: 10px; display: flex; flex-direction: column; gap: 8px; }
      #nav_row { display: flex; flex-direction: row; gap: 20px; }
      #b_left { width: 80px; height: 30px; nav-right: #b_override; }
      #b_mid  { width: 80px; height: 30px; }
      #b_override { width: 80px; height: 30px; }
      button:focus-visible { outline: 3px solid #00ffcc; }
      #txt_in { width: 80px; height: 28px; font-size: 16px; padding: 4px; }
      #ta { width: 200px; height: 64px; font-size: 16px; line-height: 20px; }
    </style></head><body>
      <div id="hover_box"><span id="hs1" style="display:inline-block;width:30px;height:20px">A</span><span id="hs2" style="display:inline-block;width:30px;height:20px">B</span></div>
      <div id="nav_row">
        <button id="b_left" tabindex="2">L</button>
        <button id="b_mid" autofocus tabindex="1">M</button>
        <button id="b_override">R</button>
        <button id="b_neg" tabindex="-1">Skip</button>
        <button id="b_hidden" hidden>Hidden</button>
        <div inert><button id="b_inert">Inert</button></div>
      </div>
      <div>
        <input id="r1" type="radio" name="grp" checked>
        <input id="r2" type="radio" name="grp">
        <label id="lbl_r2" for="r2" style="display:inline-block;width:60px;height:24px">Pick 2</label>
      </div>
      <input id="txt_in" type="text" value="">
      <textarea id="ta">line1
line2
line3</textarea>
      <select id="big_sel">
        <optgroup label="Group A">
          <option value="v0">Opt 0</option>
          <option value="v1">Opt 1</option>
          <option value="v2">Opt 2</option>
          <option value="v3">Opt 3</option>
          <option value="v4">Opt 4</option>
        </optgroup>
        <optgroup label="Group B">
          <option value="v5">Opt 5</option>
          <option value="v6">Opt 6</option>
          <option value="v7">Opt 7</option>
          <option value="v8">Opt 8</option>
          <option value="v9">Opt 9</option>
          <option value="v10">Opt 10</option>
          <option value="v11">Opt 11</option>
          <option value="v12">Opt 12</option>
        </optgroup>
      </select>
    </body></html>)";

    CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

    DongNodeHandle b_left{}, b_mid{}, b_override{}, r1{}, r2{}, lbl_r2{}, txt_in{}, ta{}, big_sel{};
    DongNodeHandle hover_box{}, hs1{}, hs2{};
    CHECK(dong_dom_query_id_str(view, sv("b_left"), &b_left) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("b_mid"), &b_mid) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("b_override"), &b_override) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("r1"), &r1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("r2"), &r2) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("lbl_r2"), &lbl_r2) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("txt_in"), &txt_in) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("ta"), &ta) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("big_sel"), &big_sel) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("hover_box"), &hover_box) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("hs1"), &hs1) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("hs2"), &hs2) == DONG_RESULT_OK);

    // 1. [autofocus] focused b_mid (tabindex=1) with :focus-visible!
    DongNodeHandle foc{};
    CHECK(dong_view_v2_get_focus(view, &foc) == DONG_RESULT_OK && foc.index == b_mid.index);
    CHECK(view->impl.matchesSelectorCss(b_mid, ":focus-visible"));

    // 2. Tab advances from tabindex=1 (b_mid) -> tabindex=2 (b_left) -> tabindex=0 (b_override),
    //    skipping tabindex="-1", [hidden], and [inert]!
    CHECK(dong_view_v2_send_key(view, DONG_KEY_TAB, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_TAB, 0) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_focus(view, &foc) == DONG_RESULT_OK && foc.index == b_left.index);

    // 3. D-pad ArrowRight on b_left honors CSS `nav-right: #b_override` (skipping b_mid)!
    CHECK(dong_view_v2_send_key(view, DONG_KEY_RIGHT, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_RIGHT, 0) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_focus(view, &foc) == DONG_RESULT_OK && foc.index == b_override.index);

    // Geometric ArrowLeft from b_override lands on nearest neighbor to its left (b_mid)!
    CHECK(dong_view_v2_send_key(view, DONG_KEY_LEFT, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_LEFT, 0) == DONG_RESULT_OK);
    CHECK(dong_view_v2_get_focus(view, &foc) == DONG_RESULT_OK && foc.index == b_mid.index);

    // 4. Listener-filtered MOUSE_MOVE (poll_queue stays empty when no MOUSE_MOVE listener exists!)
    CHECK(dong_view_v2_send_mouse_move(view, 15, 15) == DONG_RESULT_OK);
    DongUiEvent polled[16]{};
    uint32_t polled_cnt = 0;
    (void)dong_event_poll(view, DongSpan_UiEvent{polled, 16}, &polled_cnt);
    for (uint32_t i = 0; i < polled_cnt; ++i) {
        CHECK(polled[i].kind != DONG_EVT_MOUSE_MOVE);
    }

    // 5. Attach event callback: verify LCA MOUSE_ENTER/MOUSE_LEAVE, <label for="r2"> click forwarding
    //    + radio name-group exclusivity, and Enter activation on button!
    TextFilterCtx fctx{};
    CHECK(dong_event_set_callback(view, &textAndHoverFilterCb, &fctx) == DONG_RESULT_OK);
    uint64_t l_he1 = 0, l_hl1 = 0, l_he2 = 0, l_box_l = 0, l_btn_c = 0;
    CHECK(dong_event_listen(view, hs1, DONG_EVT_MOUSE_ENTER, DONG_EVT_MASK_TARGET, &l_he1) == DONG_RESULT_OK);
    CHECK(dong_event_listen(view, hs1, DONG_EVT_MOUSE_LEAVE, DONG_EVT_MASK_TARGET, &l_hl1) == DONG_RESULT_OK);
    CHECK(dong_event_listen(view, hs2, DONG_EVT_MOUSE_ENTER, DONG_EVT_MASK_TARGET, &l_he2) == DONG_RESULT_OK);
    CHECK(dong_event_listen(view, hover_box, DONG_EVT_MOUSE_LEAVE, DONG_EVT_MASK_TARGET, &l_box_l) == DONG_RESULT_OK);
    CHECK(dong_event_listen(view, b_mid, DONG_EVT_CLICK, DONG_EVT_MASK_TARGET, &l_btn_c) == DONG_RESULT_OK);

    // Press Space on focused b_mid -> activates button click!
    CHECK(dong_view_v2_send_key(view, DONG_KEY_SPACE, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_SPACE, 0) == DONG_RESULT_OK);
    CHECK(fctx.click_events == 1);

    // Move from hs1 to sibling hs2 inside hover_box: hs1 leaves, hs2 enters, hover_box (LCA) does NOT leave!
    const auto* b_hs1 = view->impl.absBoxFor(hs1);
    const auto* b_hs2 = view->impl.absBoxFor(hs2);
    CHECK(b_hs1 && b_hs2);
    CHECK(dong_view_v2_send_mouse_move(view, static_cast<int32_t>(b_hs1->x + 5), static_cast<int32_t>(b_hs1->y + 5)) == DONG_RESULT_OK);
    fctx.enter_events = fctx.leave_events = 0;
    CHECK(dong_view_v2_send_mouse_move(view, static_cast<int32_t>(b_hs2->x + 5), static_cast<int32_t>(b_hs2->y + 5)) == DONG_RESULT_OK);
    CHECK(fctx.leave_events == 1 && fctx.enter_events == 1);

    // Click <label for="r2">: checks r2 AND unchecks r1 in same radio group "grp"!
    CHECK(view->impl.arena().hasStateFlag(r1, dong::dom::kElemStateChecked));
    CHECK(!view->impl.arena().hasStateFlag(r2, dong::dom::kElemStateChecked));
    const auto* b_lbl = view->impl.absBoxFor(lbl_r2);
    CHECK(b_lbl != nullptr);
    const int32_t lx = static_cast<int32_t>(b_lbl->x + 5);
    const int32_t ly = static_cast<int32_t>(b_lbl->y + 5);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 1, lx, ly) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0, lx, ly) == DONG_RESULT_OK);
    CHECK(!view->impl.arena().hasStateFlag(r1, dong::dom::kElemStateChecked));
    CHECK(view->impl.arena().hasStateFlag(r2, dong::dom::kElemStateChecked));

    // 6. Pre-mutation cancelable TEXT_INPUT & BEFORE_INPUT + horizontal <input> scroll + IME composition
    CHECK(dong_view_v2_set_focus(view, txt_in) == DONG_RESULT_OK);
    uint64_t l_ti = 0, l_bi = 0;
    CHECK(dong_event_listen(view, txt_in, DONG_EVT_TEXT_INPUT, DONG_EVT_MASK_TARGET, &l_ti) == DONG_RESULT_OK);
    CHECK(dong_event_listen(view, txt_in, DONG_EVT_BEFORE_INPUT, DONG_EVT_MASK_TARGET, &l_bi) == DONG_RESULT_OK);

    // Digits '1','2' are canceled by textAndHoverFilterCb BEFORE mutation; letters remain!
    CHECK(dong_view_v2_send_text(view, sv("ab12cd")) == DONG_RESULT_OK);
    CHECK(fctx.blocked_digits == 2);
    DongStringView val_sv{};
    DongAtomId val_atom{};
    CHECK(dong_atom_intern(view, sv("value"), &val_atom) == DONG_RESULT_OK);
    CHECK(dong_dom_get_attr(view, txt_in, val_atom, &val_sv) == DONG_RESULT_OK);
    CHECK(std::string_view(val_sv.ptr, val_sv.len) == "abcd");

    // Blocking BEFORE_INPUT prevents mutation completely
    fctx.block_before_input = true;
    CHECK(dong_view_v2_send_text(view, sv("ZZZ")) == DONG_RESULT_OK);
    CHECK(dong_dom_get_attr(view, txt_in, val_atom, &val_sv) == DONG_RESULT_OK);
    CHECK(std::string_view(val_sv.ptr, val_sv.len) == "abcd");
    fctx.block_before_input = false;

    // Long text scrolls <input> horizontally (focusedInputScrollX > 0), and click+drag selects a substring!
    CHECK(dong_view_v2_send_text(view, sv("efghijklmnopqrstuvwxyz")) == DONG_RESULT_OK);
    CHECK(view->impl.focusedInputScrollX(txt_in) > 0.0f);

    // Pre-edit IME composition API: set composition, verify caret rect shifts right, then clear composition!
    float cx0 = 0, cy0 = 0, cw0 = 0, ch0 = 0;
    CHECK(dong_view_v2_get_ime_caret_rect(view, &cx0, &cy0, &cw0, &ch0) == DONG_RESULT_OK);
    CHECK(cw0 > 0.0f && ch0 > 0.0f);
    CHECK(dong_view_v2_set_text_composition(view, sv("\xE6\x8B\xBC\xE9\x9F\xB3"), 2, 0) == DONG_RESULT_OK);
    std::string_view comp_sv;
    int32_t comp_cur = 0, comp_sel = 0;
    CHECK(view->impl.focusedTextComposition(txt_in, comp_sv, comp_cur, comp_sel));
    CHECK(comp_sv == "\xE6\x8B\xBC\xE9\x9F\xB3" && comp_cur == 2);
    float cx1 = 0, cy1 = 0, cw1 = 0, ch1 = 0;
    CHECK(dong_view_v2_get_ime_caret_rect(view, &cx1, &cy1, &cw1, &ch1) == DONG_RESULT_OK);
    CHECK(cx1 >= cx0);
    CHECK(dong_view_v2_clear_text_composition(view) == DONG_RESULT_OK);
    CHECK(!view->impl.focusedTextComposition(txt_in, comp_sv, comp_cur, comp_sel));

    // 7. <textarea> click-to-place-caret, drag selection, and ArrowUp/ArrowDown line navigation
    const auto* b_ta = view->impl.absBoxFor(ta);
    CHECK(b_ta != nullptr);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 1,
          static_cast<int32_t>(b_ta->x + 12), static_cast<int32_t>(b_ta->y + 10)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_move(view,
          static_cast<int32_t>(b_ta->x + 45), static_cast<int32_t>(b_ta->y + 10)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0,
          static_cast<int32_t>(b_ta->x + 45), static_cast<int32_t>(b_ta->y + 10)) == DONG_RESULT_OK);
    size_t caret = 0, anchor = 0;
    CHECK(view->impl.focusedTextSelection(ta, caret, anchor));
    CHECK(caret > anchor); // mouse drag selected characters!
    // Collapse to line 1 col 2 and press ArrowDown -> moves to line 2 col 2 (byte 6 + 2 = 8)!
    CHECK(dong_view_v2_send_key(view, DONG_KEY_HOME, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_HOME, 0) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_RIGHT, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_RIGHT, 0) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_DOWN, 1) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_key(view, DONG_KEY_DOWN, 0) == DONG_RESULT_OK);
    CHECK(view->impl.focusedTextSelection(ta, caret, anchor));
    CHECK(caret == 7u); // "line1\n" (6 bytes) + 1 = index 7 on line 2!

    // 8. Scrollable <select> popup with <optgroup> (> 10 rows)
    const auto* b_sel = view->impl.absBoxFor(big_sel);
    CHECK(b_sel != nullptr);
    std::vector<dong::core::DongViewV2::SelectPopupRow> pop_rows;
    view->impl.collectSelectPopupRows(big_sel, pop_rows);
    CHECK(pop_rows.size() == 15u); // 2 <optgroup> headers + 13 <option>s
    CHECK(pop_rows[0].is_group_header && pop_rows[0].label == "Group A");
    // Open popup via click
    CHECK(dong_view_v2_send_mouse_button(view, 0, 1,
          static_cast<int32_t>(b_sel->x + 10), static_cast<int32_t>(b_sel->y + 10)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_send_mouse_button(view, 0, 0,
          static_cast<int32_t>(b_sel->x + 10), static_cast<int32_t>(b_sel->y + 10)) == DONG_RESULT_OK);
    CHECK(view->impl.openSelect().index == big_sel.index);
    dong::core::DongViewV2::SelectPopupRect pop_rect{};
    CHECK(view->impl.selectPopupRect(big_sel, pop_rect));
    CHECK(dong_view_v2_send_mouse_wheel(view,
          static_cast<int32_t>(pop_rect.x + 10), static_cast<int32_t>(pop_rect.y + 20),
          0.0f, 200.0f) == DONG_RESULT_OK);
    CHECK(view->impl.selectPopupScrollY() > 100.0f);

    // 9. Strict DongFileSystem VFS sandbox: <link rel="stylesheet"> MUST NOT escape to std::fopen!
    namespace fs = std::filesystem;
    const fs::path tmp_css = fs::temp_directory_path() / "dong_w2_strict_vfs_test.css";
    {
        std::ofstream ofs(tmp_css, std::ios::binary);
        ofs << "#vfs_probe { width: 333px; }";
    }
    DongPlatform* plat = dong_platform_get();
    DongFileSystem* orig_fs = dong_platform_get_file_system(plat);
    DongFileSystemVTable sandbox_vt{};
    sandbox_vt.exists = &denyAllVfsExists;
    sandbox_vt.read_all = &denyAllVfsReadAll;
    sandbox_vt.free_data = &denyAllVfsFree;
    DongFileSystem sandbox_fs{&sandbox_vt, nullptr};
    dong_platform_set_file_system(plat, &sandbox_fs);

    const std::string dir_str = tmp_css.parent_path().string();
    CHECK(dong_view_v2_set_resource_root(view, DongStringView{dir_str.c_str(), dir_str.size()}) == DONG_RESULT_OK);
    const char* vfs_html =
        "<html><head><link rel='stylesheet' href='dong_w2_strict_vfs_test.css'></head>"
        "<body><div id='vfs_probe' style='height:10px'></div></body></html>";
    CHECK(dong_view_v2_load_html(view, sv(vfs_html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    DongNodeHandle vfs_probe{};
    CHECK(dong_dom_query_id_str(view, sv("vfs_probe"), &vfs_probe) == DONG_RESULT_OK);
    // Because sandbox_fs denied read_all, width MUST remain auto (NOT 333px from host disk std::fopen)!
    CHECK(view->impl.styleFor(vfs_probe)->width.isAuto());

    // Restore original platform filesystem and verify normal loading succeeds!
    dong_platform_set_file_system(plat, orig_fs);
    CHECK(dong_view_v2_load_html(view, sv(vfs_html)) == DONG_RESULT_OK);
    CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
    CHECK(dong_dom_query_id_str(view, sv("vfs_probe"), &vfs_probe) == DONG_RESULT_OK);
    CHECK(view->impl.styleFor(vfs_probe)->width.isPx() &&
          near(view->impl.styleFor(vfs_probe)->width.value(), 333.0f));

    std::error_code ec;
    fs::remove(tmp_css, ec);
    dong_view_v2_destroy(view);
    return 0;
}

struct ButtonsRecord {
    DongUiEventKind kind = DONG_EVT_NONE;
    int8_t button = -1;
    uint8_t buttons = 0u;
};

static uint8_t recordButtonsCb(void* ud, DongView* /*view*/, const DongUiEvent* evt) {
    auto* vec = static_cast<std::vector<ButtonsRecord>*>(ud);
    if (vec && evt &&
        (evt->kind == DONG_EVT_MOUSE_DOWN ||
         evt->kind == DONG_EVT_MOUSE_UP ||
         evt->kind == DONG_EVT_MOUSE_MOVE)) {
        vec->push_back(ButtonsRecord{evt->kind, evt->button, evt->buttons});
    }
    return DONG_EVT_ACTION_NONE;
}

static int test_w5_pseudo_survival_rare_cow_buttons_and_script_detach() {
    // 1. ::before / ::after survival across setElementTextContent + filtering in dong_dom_get_*
    {
        DongView* view = dong_view_v2_create(640, 480);
        CHECK(view != nullptr);
        const char* html = R"(<!DOCTYPE html>
<html>
<head>
  <style>
    #badge::before { content: "["; color: #ff0000; }
    #badge::after  { content: "]"; color: #00ff00; }
  </style>
</head>
<body>
  <div id="badge"><span id="s1">A</span><span id="s2">B</span></div>
</body>
</html>)";
        CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
        CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

        DongNodeHandle badge{}, s1{}, s2{};
        CHECK(dong_dom_query_id_str(view, sv("badge"), &badge) == DONG_RESULT_OK);
        CHECK(dong_dom_query_id_str(view, sv("s1"), &s1) == DONG_RESULT_OK);
        CHECK(dong_dom_query_id_str(view, sv("s2"), &s2) == DONG_RESULT_OK);

        const auto& arena = view->impl.arena();
        CHECK(arena.nodeKind(arena.firstChild(badge)) == DONG_NODE_PSEUDO_ELEMENT);
        CHECK(arena.nodeKind(arena.lastChild(badge)) == DONG_NODE_PSEUDO_ELEMENT);

        // Public dong_dom_get_* must skip DONG_NODE_PSEUDO_ELEMENT in all 4 directions.
        DongNodeHandle fc{}, lc{}, prev{}, next{};
        CHECK(dong_dom_get_first_child(view, badge, &fc) == DONG_RESULT_OK);
        CHECK(fc.index == s1.index && fc.generation == s1.generation);
        CHECK(dong_dom_get_last_child(view, badge, &lc) == DONG_RESULT_OK);
        CHECK(lc.index == s2.index && lc.generation == s2.generation);
        CHECK(dong_dom_get_prev_sibling(view, s1, &prev) == DONG_RESULT_OK);
        CHECK(prev.index == 0u && prev.generation == 0u);
        CHECK(dong_dom_get_next_sibling(view, s1, &next) == DONG_RESULT_OK);
        CHECK(next.index == s2.index && next.generation == s2.generation);
        CHECK(dong_dom_get_prev_sibling(view, s2, &prev) == DONG_RESULT_OK);
        CHECK(prev.index == s1.index && prev.generation == s1.generation);
        CHECK(dong_dom_get_next_sibling(view, s2, &next) == DONG_RESULT_OK);
        CHECK(next.index == 0u && next.generation == 0u);

        // Replace textContent via batch DONG_MUT_SET_ELEMENT_TEXT -> ::before and ::after must survive!
        const char* new_txt = "UPDATED";
        DongDomMutation mut{};
        mut.op = DONG_MUT_SET_ELEMENT_TEXT;
        mut.target = badge;
        mut.payload.slice = DongDomSlice32{0u, 7u};
        DongDomMutationBatch batch{};
        batch.mutations = DongReadSpan_DomMutation{&mut, 1u};
        batch.string_data = DongReadSpan_u8{reinterpret_cast<const uint8_t*>(new_txt), 7u};
        CHECK(dong_dom_apply_mutations(view, &batch, nullptr) == DONG_RESULT_OK);
        CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

        CHECK(arena.nodeKind(arena.firstChild(badge)) == DONG_NODE_PSEUDO_ELEMENT);
        CHECK(arena.nodeKind(arena.lastChild(badge)) == DONG_NODE_PSEUDO_ELEMENT);
        CHECK(view->impl.collectTextContent(badge) == "UPDATED");

        DongNodeHandle only_txt{};
        CHECK(dong_dom_get_first_child(view, badge, &only_txt) == DONG_RESULT_OK);
        CHECK(arena.isAlive(only_txt) && arena.nodeKind(only_txt) == DONG_NODE_TEXT);
        CHECK(dong_dom_get_last_child(view, badge, &lc) == DONG_RESULT_OK);
        CHECK(lc.index == only_txt.index && lc.generation == only_txt.generation);
        CHECK(dong_dom_get_prev_sibling(view, only_txt, &prev) == DONG_RESULT_OK && prev.index == 0u);
        CHECK(dong_dom_get_next_sibling(view, only_txt, &next) == DONG_RESULT_OK && next.index == 0u);

        // Clearing to empty textContent also preserves ::before / ::after while public children report empty.
        CHECK(view->impl.setElementTextContent(badge, "") == DONG_RESULT_OK);
        CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);
        CHECK(arena.nodeKind(arena.firstChild(badge)) == DONG_NODE_PSEUDO_ELEMENT);
        CHECK(arena.nodeKind(arena.lastChild(badge)) == DONG_NODE_PSEUDO_ELEMENT);
        CHECK(dong_dom_get_first_child(view, badge, &fc) == DONG_RESULT_OK && fc.index == 0u);
        CHECK(dong_dom_get_last_child(view, badge, &lc) == DONG_RESULT_OK && lc.index == 0u);

        dong_view_v2_destroy(view);
    }

    // 2. StyleRareData CoW sharing on descendants of an ancestor with non-inherited StyleRareData
    {
        DongView* view = dong_view_v2_create(640, 480);
        CHECK(view != nullptr);
        const char* html = R"(<!DOCTYPE html>
<html>
<head>
  <style>
    #anc {
      min-width: 120px;
      aspect-ratio: 2 / 1;
      box-shadow: 0 4px 10px rgba(0, 0, 0, 0.4);
    }
    #child { width: 80px; height: 24px; color: #224466; }
    #grand { width: 40px; height: 12px; background-color: #ddeeff; }
    #tbl   { display: table; border-spacing: 9px 13px; }
    #cell  { display: table-cell; }
  </style>
</head>
<body>
  <div id="anc"><div id="child"><span id="grand">ok</span></div></div>
  <table id="tbl"><tr><td id="cell">c</td></tr></table>
</body>
</html>)";
        CHECK(dong_view_v2_load_html(view, sv(html)) == DONG_RESULT_OK);
        CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

        DongNodeHandle anc{}, child{}, grand{}, tbl{}, cell{};
        CHECK(dong_dom_query_id_str(view, sv("anc"), &anc) == DONG_RESULT_OK);
        CHECK(dong_dom_query_id_str(view, sv("child"), &child) == DONG_RESULT_OK);
        CHECK(dong_dom_query_id_str(view, sv("grand"), &grand) == DONG_RESULT_OK);
        CHECK(dong_dom_query_id_str(view, sv("tbl"), &tbl) == DONG_RESULT_OK);
        CHECK(dong_dom_query_id_str(view, sv("cell"), &cell) == DONG_RESULT_OK);

        const auto* st_anc = view->impl.styleFor(anc);
        const auto* st_child = view->impl.styleFor(child);
        const auto* st_grand = view->impl.styleFor(grand);
        const auto* st_cell = view->impl.styleFor(cell);
        CHECK(st_anc && st_child && st_grand && st_cell);
        CHECK(!st_anc->hasDefaultRare());
        CHECK(st_child->hasDefaultRare());
        CHECK(st_grand->hasDefaultRare());
        CHECK(&st_child->rare() == &st_grand->rare());
        CHECK(!st_cell->hasDefaultRare());
        CHECK(near(st_cell->rare().border_spacing_x, 9.0f, 0.01f));
        CHECK(near(st_cell->rare().border_spacing_y, 13.0f, 0.01f));

        dong_view_v2_destroy(view);
    }

    // 3. DongUiEvent::buttons W3C bitmask mapping (Left=1, Right=2, Middle=4)
    {
        DongView* view = dong_view_v2_create(320, 240);
        CHECK(view != nullptr);
        CHECK(dong_view_v2_load_html(
                  view,
                  sv("<html><body style='margin:0'><div id='pad' style='width:200px;height:200px'></div></body></html>")) ==
              DONG_RESULT_OK);
        CHECK(dong_view_v2_layout(view) == DONG_RESULT_OK);

        DongNodeHandle pad{};
        CHECK(dong_dom_query_id_str(view, sv("pad"), &pad) == DONG_RESULT_OK);

        std::vector<ButtonsRecord> recs;
        CHECK(dong_event_set_callback(view, &recordButtonsCb, &recs) == DONG_RESULT_OK);
        uint64_t lid_down = 0, lid_up = 0, lid_move = 0;
        CHECK(dong_event_listen(view, pad, DONG_EVT_MOUSE_DOWN, DONG_EVT_MASK_TARGET, &lid_down) == DONG_RESULT_OK);
        CHECK(dong_event_listen(view, pad, DONG_EVT_MOUSE_UP, DONG_EVT_MASK_TARGET, &lid_up) == DONG_RESULT_OK);
        CHECK(dong_event_listen(view, pad, DONG_EVT_MOUSE_MOVE, DONG_EVT_MASK_TARGET, &lid_move) == DONG_RESULT_OK);

        // Right button (button=2) -> buttons=2
        CHECK(dong_view_v2_send_mouse_button(view, 2, 1, 40, 40) == DONG_RESULT_OK);
        CHECK(!recs.empty() && recs.back().kind == DONG_EVT_MOUSE_DOWN &&
              recs.back().button == 2 && recs.back().buttons == 2u);

        // Middle button (button=1) while Right held -> buttons = 2 | 4 = 6
        CHECK(dong_view_v2_send_mouse_button(view, 1, 1, 40, 40) == DONG_RESULT_OK);
        CHECK(recs.back().kind == DONG_EVT_MOUSE_DOWN &&
              recs.back().button == 1 && recs.back().buttons == 6u);

        // Mouse move preserves buttons = 6
        CHECK(dong_view_v2_send_mouse_move(view, 50, 50) == DONG_RESULT_OK);
        CHECK(recs.back().kind == DONG_EVT_MOUSE_MOVE && recs.back().buttons == 6u);

        // Release Right -> buttons = 4 (Middle still held)
        CHECK(dong_view_v2_send_mouse_button(view, 2, 0, 50, 50) == DONG_RESULT_OK);
        CHECK(recs.back().kind == DONG_EVT_MOUSE_UP &&
              recs.back().button == 2 && recs.back().buttons == 4u);

        // Press Left (button=0) -> buttons = 4 | 1 = 5
        CHECK(dong_view_v2_send_mouse_button(view, 0, 1, 50, 50) == DONG_RESULT_OK);
        CHECK(recs.back().kind == DONG_EVT_MOUSE_DOWN &&
              recs.back().button == 0 && recs.back().buttons == 5u);

        // Release Middle and Left -> buttons = 0
        CHECK(dong_view_v2_send_mouse_button(view, 1, 0, 50, 50) == DONG_RESULT_OK);
        CHECK(recs.back().buttons == 1u);
        CHECK(dong_view_v2_send_mouse_button(view, 0, 0, 50, 50) == DONG_RESULT_OK);
        CHECK(recs.back().buttons == 0u);

        dong_view_v2_destroy(view);
    }

#if DONG_TEST_HAS_TSFG_ENGINE
    // 4. TsfgScriptEngineV2 detachView core-listener cleanup & non-zero invalid view_id isolation
    {
        DongView* v1 = dong_view_v2_create(320, 240);
        DongView* v2 = dong_view_v2_create(320, 240);
        CHECK(v1 && v2);
        CHECK(dong_view_v2_load_html(v1, sv("<html><body><div id='shared_id'>1</div></body></html>")) == DONG_RESULT_OK);
        CHECK(dong_view_v2_load_html(v2, sv("<html><body><div id='shared_id'>2</div></body></html>")) == DONG_RESULT_OK);

        DongScriptEngineV2* eng = dong_script_v2_create(v1, "v1");
        CHECK(eng != nullptr);
        uint32_t vid2 = 0u;
        CHECK(dong_script_v2_attach_view(eng, v2, "v2", &vid2) == DONG_RESULT_OK);
        CHECK(vid2 != 0u);

        const uint64_t v2_box = eng->impl.dong_host_get_by_id(vid2, "shared_id");
        CHECK(v2_box != 0u);
        eng->impl.dong_host_listen(vid2, v2_box, "click", 101u, DONG_EVT_MASK_TARGET | DONG_EVT_MASK_BUBBLE);
        eng->impl.dong_host_timer_set(vid2, 201u, 5.0, true);
        eng->impl.dong_host_raf_request(vid2, 301u);
        CHECK(v2->impl.listeners().size() == 1u);

        // Detaching v2 MUST remove core listeners from v2 AND isolate stale vid2 from falling back to v1!
        CHECK(dong_script_v2_detach_view(eng, v2) == DONG_RESULT_OK);
        CHECK(v2->impl.listeners().empty());
        CHECK(eng->impl.dong_host_get_by_id(vid2, "shared_id") == 0u);
        CHECK(eng->impl.dong_host_get_by_id(0u, "shared_id") != 0u);

        dong_script_v2_destroy(eng);
        dong_view_v2_destroy(v2);
        dong_view_v2_destroy(v1);
    }
#endif

    return 0;
}

int main() {
    if (test_abi_contract_hash() != 0) return 1;
    if (test_html_css_grid_flex_taffy_layout() != 0) return 1;
    if (test_batch_mutations_and_stale_handles() != 0) return 1;
    if (test_single_pass_events_and_view_isolation() != 0) return 1;
    if (test_scene_and_direct_draw_and_isolation() != 0) return 1;
    if (test_w2_incremental_dirty_pipeline_and_persistent_taffy() != 0) return 1;
    if (test_w2_position_fixed_under_scroll_and_clip() != 0) return 1;
    if (test_w2_multispan_ifc_and_inline_block_baseline() != 0) return 1;
    if (test_w2_grid_units_calc_percent_table_and_transforms() != 0) return 1;
    if (test_w2_forms_keyboard_spatial_nav_ime_and_strict_vfs() != 0) return 1;
    if (test_w5_pseudo_survival_rare_cow_buttons_and_script_detach() != 0) return 1;
    std::printf("ALL test_dong_runtime_v2 CHECKS PASSED\n");
    return 0;
}
