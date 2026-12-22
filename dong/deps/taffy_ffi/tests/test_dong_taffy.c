#include "dong_taffy.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

static void check_true(int cond, const char* msg, int line) {
    if (!cond) {
        fprintf(stderr, "FAIL line %d: %s\n", line, msg);
        g_failures++;
    }
}

static void check_near(float actual, float expected, float eps, const char* msg, int line) {
    if (!(fabsf(actual - expected) <= eps)) {
        fprintf(stderr, "FAIL line %d: %s (actual=%.3f expected=%.3f)\n",
                line, msg, (double)actual, (double)expected);
        g_failures++;
    }
}

#define CHECK(cond) check_true((cond), #cond, __LINE__)
#define CHECK_NEAR(a, b) check_near((a), (b), 0.5f, #a " ~= " #b, __LINE__)

typedef struct TextLeaf {
    const char* text;
    float char_w;
    float line_h;
    int measure_calls;
} TextLeaf;

/* Deterministic word-wrapping text measurement callback. */
static void measure_text_leaf(
    void* node_context,
    float known_w,
    float known_h,
    float avail_w,
    float avail_h,
    DongTaffyAvailableSpaceKind w_kind,
    DongTaffyAvailableSpaceKind h_kind,
    DongTaffySize* out_size) {
    (void)avail_h;
    (void)h_kind;
    TextLeaf* leaf = (TextLeaf*)node_context;
    leaf->measure_calls++;

    if (!isnan(known_w) && !isnan(known_h)) {
        out_size->width = known_w;
        out_size->height = known_h;
        return;
    }

    const size_t len = strlen(leaf->text);
    /* Compute max word width (min-content) and full line width (max-content). */
    size_t max_word = 0;
    size_t cur_word = 0;
    for (size_t i = 0; i <= len; i++) {
        if (leaf->text[i] == ' ' || leaf->text[i] == '\0') {
            if (cur_word > max_word) max_word = cur_word;
            cur_word = 0;
        } else {
            cur_word++;
        }
    }

    float max_line_w = 0.0f;
    if (!isnan(known_w)) {
        max_line_w = known_w;
    } else if (w_kind == DONG_TAFFY_AVAILABLE_DEFINITE) {
        max_line_w = avail_w;
    } else if (w_kind == DONG_TAFFY_AVAILABLE_MIN_CONTENT) {
        max_line_w = (float)max_word * leaf->char_w;
    } else {
        max_line_w = (float)len * leaf->char_w;
    }

    if (max_line_w < 1.0f) {
        max_line_w = 1.0f;
    }

    /* Greedy word wrap. */
    size_t max_chars = (size_t)(max_line_w / leaf->char_w);
    if (max_chars < 1) max_chars = 1;

    int lines = 1;
    size_t col = 0;
    size_t widest_line = 0;
    size_t i = 0;
    while (i < len) {
        while (i < len && leaf->text[i] == ' ') i++;
        if (i >= len) break;
        size_t start = i;
        while (i < len && leaf->text[i] != ' ') i++;
        size_t wlen = i - start;
        if (col == 0) {
            col = wlen;
        } else if (col + 1 + wlen <= max_chars) {
            col += 1 + wlen;
        } else {
            if (col > widest_line) widest_line = col;
            lines++;
            col = wlen;
        }
    }
    if (col > widest_line) widest_line = col;

    out_size->width = !isnan(known_w) ? known_w : ((float)widest_line * leaf->char_w);
    out_size->height = !isnan(known_h) ? known_h : ((float)lines * leaf->line_h);
}

static void test_safety_and_handles(void) {
    DongTaffyStyle s;
    dong_taffy_style_init(&s);
    DongTaffyLayout lay;
    int dirty = 0;

    /* NULL tree and pointer checks. */
    CHECK(dong_taffy_total_node_count(NULL) == 0);
    CHECK(dong_taffy_new_leaf(NULL, &s) == DONG_TAFFY_INVALID_NODE);
    CHECK(dong_taffy_new_with_children(NULL, &s, NULL, 0) == DONG_TAFFY_INVALID_NODE);
    CHECK(dong_taffy_add_child(NULL, 1, 2) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_insert_child_at(NULL, 1, 0, 2) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_remove_child(NULL, 1, 2) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_remove(NULL, 1) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_set_children(NULL, 1, NULL, 0) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_mark_dirty(NULL, 1) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_is_dirty(NULL, 1, &dirty) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_compute_layout(NULL, 1, 100.0f, 100.0f) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_get_layout(NULL, 1, &lay) == DONG_TAFFY_ERR_NULL_PTR);
    dong_taffy_clear(NULL);
    dong_taffy_destroy(NULL);
    dong_taffy_style_init(NULL);

    DongTaffyTree* tree = dong_taffy_create();
    CHECK(tree != NULL);
    CHECK(dong_taffy_new_leaf(tree, NULL) == DONG_TAFFY_INVALID_NODE);
    CHECK(dong_taffy_get_layout(tree, DONG_TAFFY_INVALID_NODE, &lay) == DONG_TAFFY_ERR_INVALID_NODE);
    CHECK(dong_taffy_mark_dirty(tree, 0xDEADBEEFCAFEBABEull) == DONG_TAFFY_ERR_INVALID_NODE);

    DongTaffyNode a = dong_taffy_new_leaf(tree, &s);
    DongTaffyNode b = dong_taffy_new_leaf(tree, &s);
    CHECK(a != DONG_TAFFY_INVALID_NODE && b != DONG_TAFFY_INVALID_NODE);
    CHECK(dong_taffy_total_node_count(tree) == 2);

    /* Null out pointers. */
    CHECK(dong_taffy_get_layout(tree, a, NULL) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_is_dirty(tree, a, NULL) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_set_style(tree, a, NULL) == DONG_TAFFY_ERR_NULL_PTR);
    CHECK(dong_taffy_set_children(tree, a, NULL, 1) == DONG_TAFFY_ERR_NULL_PTR);

    /* Cycle & duplicate & non-child checks. */
    CHECK(dong_taffy_add_child(tree, a, a) == DONG_TAFFY_ERR_CYCLE);
    CHECK(dong_taffy_add_child(tree, a, b) == DONG_TAFFY_OK);
    CHECK(dong_taffy_add_child(tree, a, b) == DONG_TAFFY_ERR_DUPLICATE_CHILD);
    CHECK(dong_taffy_add_child(tree, b, a) == DONG_TAFFY_ERR_CYCLE);
    CHECK(dong_taffy_insert_child_at(tree, a, 5, b) == DONG_TAFFY_ERR_CYCLE ||
          dong_taffy_insert_child_at(tree, a, 5, b) == DONG_TAFFY_ERR_INDEX_OUT_OF_BOUNDS);
    CHECK(dong_taffy_remove_child(tree, b, a) == DONG_TAFFY_ERR_NOT_A_CHILD);

    DongTaffyNode dup[2] = {b, b};
    CHECK(dong_taffy_set_children(tree, a, dup, 2) == DONG_TAFFY_ERR_DUPLICATE_CHILD);

    /* Stale handle invalidation after remove & clear. */
    CHECK(dong_taffy_remove(tree, b) == DONG_TAFFY_OK);
    CHECK(dong_taffy_remove(tree, b) == DONG_TAFFY_ERR_INVALID_NODE);
    CHECK(dong_taffy_get_layout(tree, b, &lay) == DONG_TAFFY_ERR_INVALID_NODE);

    DongTaffyNode c = dong_taffy_new_leaf(tree, &s);
    CHECK(c != b); /* Generation bumped! */
    dong_taffy_clear(tree);
    CHECK(dong_taffy_total_node_count(tree) == 0);
    CHECK(dong_taffy_get_layout(tree, a, &lay) == DONG_TAFFY_ERR_INVALID_NODE);
    CHECK(dong_taffy_get_layout(tree, c, &lay) == DONG_TAFFY_ERR_INVALID_NODE);

    dong_taffy_destroy(tree);
}

static void test_flex_row_col_wrap_gap_grow(void) {
    DongTaffyTree* tree = dong_taffy_create();
    dong_taffy_set_rounding(tree, 0);

    /* Flex row with fixed + grow items and gap. */
    DongTaffyStyle c1, c2, c3, row;
    dong_taffy_style_init(&c1);
    c1.size.width = dong_taffy_px(100.0f);
    c1.size.height = dong_taffy_px(40.0f);

    dong_taffy_style_init(&c2);
    c2.flex_grow = 1.0f;
    c2.size.height = dong_taffy_px(40.0f);

    dong_taffy_style_init(&c3);
    c3.flex_grow = 2.0f;
    c3.size.height = dong_taffy_px(40.0f);

    dong_taffy_style_init(&row);
    row.display = DONG_TAFFY_DISPLAY_FLEX;
    row.flex_direction = DONG_TAFFY_FLEX_ROW;
    row.gap.width = dong_taffy_px(10.0f);
    row.padding.left = dong_taffy_px(5.0f);
    row.padding.right = dong_taffy_px(5.0f);
    row.size.width = dong_taffy_px(430.0f);

    DongTaffyNode n1 = dong_taffy_new_leaf(tree, &c1);
    DongTaffyNode n2 = dong_taffy_new_leaf(tree, &c2);
    DongTaffyNode n3 = dong_taffy_new_leaf(tree, &c3);
    DongTaffyNode row_children[3] = {n1, n2, n3};
    DongTaffyNode root = dong_taffy_new_with_children(tree, &row, row_children, 3);

    CHECK(dong_taffy_compute_layout(tree, root, 430.0f, 300.0f) == DONG_TAFFY_OK);
    DongTaffyLayout l1, l2, l3, lr;
    CHECK(dong_taffy_get_layout(tree, n1, &l1) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, n2, &l2) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, n3, &l3) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, root, &lr) == DONG_TAFFY_OK);

    /* Remaining width = 430 - 10(pad) - 20(gaps) - 100(n1) = 300 -> 100 + 200 */
    CHECK_NEAR(l1.location.x, 5.0f);
    CHECK_NEAR(l1.size.width, 100.0f);
    CHECK_NEAR(l2.location.x, 115.0f);
    CHECK_NEAR(l2.size.width, 100.0f);
    CHECK_NEAR(l3.location.x, 225.0f);
    CHECK_NEAR(l3.size.width, 200.0f);
    CHECK_NEAR(lr.size.height, 40.0f);
    CHECK_NEAR(lr.padding.left, 5.0f);

    /* Flex wrap + column gap + row gap + margin auto centering. */
    DongTaffyStyle ws, is;
    dong_taffy_style_init(&ws);
    ws.display = DONG_TAFFY_DISPLAY_FLEX;
    ws.flex_direction = DONG_TAFFY_FLEX_ROW;
    ws.flex_wrap = DONG_TAFFY_FLEX_WRAP;
    ws.gap.width = dong_taffy_px(10.0f);
    ws.gap.height = dong_taffy_px(8.0f);
    ws.size.width = dong_taffy_px(220.0f);

    dong_taffy_style_init(&is);
    is.size.width = dong_taffy_px(100.0f);
    is.size.height = dong_taffy_px(30.0f);

    DongTaffyNode w1 = dong_taffy_new_leaf(tree, &is);
    DongTaffyNode w2 = dong_taffy_new_leaf(tree, &is);
    DongTaffyNode w3 = dong_taffy_new_leaf(tree, &is);
    DongTaffyNode wc[3] = {w1, w2, w3};
    DongTaffyNode wrap = dong_taffy_new_with_children(tree, &ws, wc, 3);

    /* Margin auto in column flex parent. */
    DongTaffyStyle ms;
    dong_taffy_style_init(&ms);
    ms.size.width = dong_taffy_px(80.0f);
    ms.size.height = dong_taffy_px(20.0f);
    ms.margin.left = dong_taffy_auto();
    ms.margin.right = dong_taffy_auto();
    DongTaffyNode centered = dong_taffy_new_leaf(tree, &ms);

    DongTaffyStyle cols;
    dong_taffy_style_init(&cols);
    cols.display = DONG_TAFFY_DISPLAY_FLEX;
    cols.flex_direction = DONG_TAFFY_FLEX_COLUMN;
    cols.gap.height = dong_taffy_px(10.0f);
    cols.size.width = dong_taffy_px(220.0f);
    DongTaffyNode col_children[2] = {wrap, centered};
    DongTaffyNode col = dong_taffy_new_with_children(tree, &cols, col_children, 2);

    CHECK(dong_taffy_compute_layout(tree, col, 220.0f, 300.0f) == DONG_TAFFY_OK);
    DongTaffyLayout lw1, lw2, lw3, lw, lc;
    CHECK(dong_taffy_get_layout(tree, w1, &lw1) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, w2, &lw2) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, w3, &lw3) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, wrap, &lw) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, centered, &lc) == DONG_TAFFY_OK);

    CHECK_NEAR(lw1.location.x, 0.0f);
    CHECK_NEAR(lw2.location.x, 110.0f);
    CHECK_NEAR(lw3.location.x, 0.0f);
    CHECK_NEAR(lw3.location.y, 38.0f);
    CHECK_NEAR(lw.size.height, 68.0f);
    CHECK_NEAR(lc.location.x, 70.0f);
    CHECK_NEAR(lc.location.y, 78.0f);
    CHECK_NEAR(lc.margin.left, 70.0f);

    /* Box-sizing content-box vs border-box. */
    DongTaffyStyle cbs;
    dong_taffy_style_init(&cbs);
    cbs.box_sizing = DONG_TAFFY_BOX_SIZING_CONTENT_BOX;
    cbs.size.width = dong_taffy_px(100.0f);
    cbs.size.height = dong_taffy_px(50.0f);
    cbs.padding.left = dong_taffy_px(10.0f);
    cbs.padding.right = dong_taffy_px(10.0f);
    cbs.border.top = dong_taffy_px(2.0f);
    cbs.border.bottom = dong_taffy_px(3.0f);
    DongTaffyNode cb_node = dong_taffy_new_leaf(tree, &cbs);
    CHECK(dong_taffy_compute_layout(tree, cb_node, 400.0f, 400.0f) == DONG_TAFFY_OK);
    DongTaffyLayout lcb;
    CHECK(dong_taffy_get_layout(tree, cb_node, &lcb) == DONG_TAFFY_OK);
    CHECK_NEAR(lcb.size.width, 120.0f);
    CHECK_NEAR(lcb.size.height, 55.0f);
    CHECK_NEAR(lcb.border.top, 2.0f);
    CHECK_NEAR(lcb.border.bottom, 3.0f);

    dong_taffy_destroy(tree);
}

static void test_block_and_overflow_content_size(void) {
    DongTaffyTree* tree = dong_taffy_create();
    dong_taffy_set_rounding(tree, 0);

    DongTaffyStyle b1, b2, blk;
    dong_taffy_style_init(&b1);
    b1.display = DONG_TAFFY_DISPLAY_BLOCK;
    b1.size.height = dong_taffy_px(50.0f);
    b1.margin.bottom = dong_taffy_px(20.0f);

    dong_taffy_style_init(&b2);
    b2.display = DONG_TAFFY_DISPLAY_BLOCK;
    b2.size.height = dong_taffy_px(120.0f);
    b2.margin.top = dong_taffy_px(15.0f);

    dong_taffy_style_init(&blk);
    blk.display = DONG_TAFFY_DISPLAY_BLOCK;
    blk.size.width = dong_taffy_px(300.0f);
    blk.size.height = dong_taffy_px(100.0f);
    blk.overflow_y = DONG_TAFFY_OVERFLOW_SCROLL;
    blk.scrollbar_width = 12.0f;

    DongTaffyNode n1 = dong_taffy_new_leaf(tree, &b1);
    DongTaffyNode n2 = dong_taffy_new_leaf(tree, &b2);
    DongTaffyNode children[2] = {n1, n2};
    DongTaffyNode root = dong_taffy_new_with_children(tree, &blk, children, 2);

    CHECK(dong_taffy_compute_layout(tree, root, 300.0f, 300.0f) == DONG_TAFFY_OK);
    DongTaffyLayout l1, l2, lr;
    CHECK(dong_taffy_get_layout(tree, n1, &l1) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, n2, &l2) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, root, &lr) == DONG_TAFFY_OK);

    /* Vertical scrollbar consumes 12px horizontally -> block children stretch to 288px. */
    CHECK_NEAR(l1.size.width, 288.0f);
    CHECK_NEAR(lr.scrollbar_size.width, 12.0f);
    /* Adjacent vertical margins collapse: max(20, 15) = 20 -> y = 70. */
    CHECK_NEAR(l2.location.y, 70.0f);
    /* Content exceeds 100px viewport height: bottom = 70 + 120 = 190 -> scroll_size.height = 90. */
    CHECK(lr.content_size.height >= 190.0f);
    CHECK_NEAR(lr.scroll_size.height, 90.0f);

    dong_taffy_destroy(tree);
}

static void test_grid_and_nested_wrapped_text(void) {
    DongTaffyTree* tree = dong_taffy_create();
    dong_taffy_set_measure_fn(tree, measure_text_leaf);
    dong_taffy_set_rounding(tree, 0);

    /* Grid: 100px | 20% | repeat(2, 1fr) with gap 10px inside 530px container:
     * gaps = 3 * 10 = 30px
     * 100px + 20% of 530 (106px) = 206px
     * remaining = 530 - 30 - 206 = 294px -> each 1fr = 147px */
    DongTaffyTrackSizing rep_tracks[1] = {dong_taffy_track_fr(1.0f)};
    DongTaffyGridTemplateComponent cols[3] = {
        dong_taffy_grid_single(dong_taffy_track_px(100.0f)),
        dong_taffy_grid_single(dong_taffy_track_percent(0.2f)),
        dong_taffy_grid_repeat_count(2, rep_tracks, 1),
    };
    DongTaffyTrackSizing auto_rows[1] = {
        dong_taffy_track_minmax(dong_taffy_bound_px(30.0f), dong_taffy_bound_auto()),
    };

    DongTaffyStyle gs;
    dong_taffy_style_init(&gs);
    gs.display = DONG_TAFFY_DISPLAY_GRID;
    gs.size.width = dong_taffy_px(530.0f);
    gs.gap.width = dong_taffy_px(10.0f);
    gs.gap.height = dong_taffy_px(12.0f);
    gs.grid_template_columns = cols;
    gs.grid_template_columns_len = 3;
    gs.grid_auto_rows = auto_rows;
    gs.grid_auto_rows_len = 1;

    /* Item 0: spans columns 1..span 2 (100 + 10 + 106 = 216px). */
    DongTaffyStyle i0s;
    dong_taffy_style_init(&i0s);
    i0s.grid_column.start = dong_taffy_placement_line(1);
    i0s.grid_column.end = dong_taffy_placement_span(2);
    i0s.size.height = dong_taffy_px(40.0f);
    DongTaffyNode item0 = dong_taffy_new_leaf(tree, &i0s);

    /* Item 1: in col 3..span 2 (147 + 10 + 147 = 304px) with nested wrapped text leaf. */
    TextLeaf wrapped_text = {
        "hello world wrapping inside real grid column width measurement test",
        10.0f,
        20.0f,
        0,
    };
    DongTaffyStyle ts;
    dong_taffy_style_init(&ts);
    DongTaffyNode text_leaf = dong_taffy_new_leaf_with_context(tree, &ts, &wrapped_text);

    DongTaffyStyle i1s;
    dong_taffy_style_init(&i1s);
    i1s.display = DONG_TAFFY_DISPLAY_FLEX;
    i1s.flex_direction = DONG_TAFFY_FLEX_COLUMN;
    i1s.padding.left = dong_taffy_px(4.0f);
    i1s.padding.right = dong_taffy_px(4.0f);
    i1s.padding.top = dong_taffy_px(5.0f);
    i1s.padding.bottom = dong_taffy_px(5.0f);
    i1s.grid_column.start = dong_taffy_placement_line(3);
    i1s.grid_column.end = dong_taffy_placement_span(2);
    DongTaffyNode i1_children[1] = {text_leaf};
    DongTaffyNode item1 = dong_taffy_new_with_children(tree, &i1s, i1_children, 1);

    /* Item 2: placed on row 2, verifies auto-height row 1 pushes siblings down! */
    DongTaffyStyle i2s;
    dong_taffy_style_init(&i2s);
    i2s.size.height = dong_taffy_px(30.0f);
    DongTaffyNode item2 = dong_taffy_new_leaf(tree, &i2s);

    DongTaffyNode g_children[3] = {item0, item1, item2};
    DongTaffyNode grid = dong_taffy_new_with_children(tree, &gs, g_children, 3);

    /* Sibling directly below grid inside a vertical flex container. */
    DongTaffyStyle sibs;
    dong_taffy_style_init(&sibs);
    sibs.size.height = dong_taffy_px(25.0f);
    DongTaffyNode sibling = dong_taffy_new_leaf(tree, &sibs);

    DongTaffyStyle roots;
    dong_taffy_style_init(&roots);
    roots.display = DONG_TAFFY_DISPLAY_FLEX;
    roots.flex_direction = DONG_TAFFY_FLEX_COLUMN;
    roots.size.width = dong_taffy_px(530.0f);
    DongTaffyNode r_children[2] = {grid, sibling};
    DongTaffyNode root = dong_taffy_new_with_children(tree, &roots, r_children, 2);

    CHECK(dong_taffy_compute_layout(tree, root, 530.0f, 800.0f) == DONG_TAFFY_OK);

    DongTaffyLayout l0, l1, lt, l2, lg, lsib;
    CHECK(dong_taffy_get_layout(tree, item0, &l0) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, item1, &l1) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, text_leaf, &lt) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, item2, &l2) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, grid, &lg) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, sibling, &lsib) == DONG_TAFFY_OK);

    CHECK(wrapped_text.measure_calls > 0);
    CHECK_NEAR(l0.location.x, 0.0f);
    CHECK_NEAR(l0.size.width, 216.0f);
    CHECK_NEAR(l1.location.x, 226.0f);
    CHECK_NEAR(l1.size.width, 304.0f);
    /* Text leaf gets 304 - 8 padding = 296px -> 29 chars/line:
     * L1: "hello world wrapping inside" (27)
     * L2: "real grid column width" (22)
     * L3: "measurement test" (16) -> 3 lines * 20 = 60px! */
    CHECK_NEAR(lt.size.height, 60.0f);
    CHECK_NEAR(l1.size.height, 70.0f); /* 60 + 5 top + 5 bottom */
    /* Row 2 starts at 70 + 12 gap = 82px! */
    CHECK_NEAR(l2.location.y, 82.0f);
    /* Grid total height = 70 + 12 + 30 = 112px; sibling pushed right below grid! */
    CHECK_NEAR(lg.size.height, 112.0f);
    CHECK_NEAR(lsib.location.y, 112.0f);

    /* Test repeat(auto-fill, minmax(100px, 1fr)) inside 320px container -> 3 cols (100+10+100+10+100). */
    DongTaffyTrackSizing af_tracks[1] = {
        dong_taffy_track_minmax(dong_taffy_bound_px(100.0f), dong_taffy_bound_fr(1.0f)),
    };
    DongTaffyGridTemplateComponent af_cols[1] = {
        dong_taffy_grid_repeat_auto_fill(af_tracks, 1),
    };
    DongTaffyStyle afs;
    dong_taffy_style_init(&afs);
    afs.display = DONG_TAFFY_DISPLAY_GRID;
    afs.size.width = dong_taffy_px(320.0f);
    afs.gap.width = dong_taffy_px(10.0f);
    afs.grid_template_columns = af_cols;
    afs.grid_template_columns_len = 1;
    DongTaffyStyle boxs;
    dong_taffy_style_init(&boxs);
    boxs.size.height = dong_taffy_px(20.0f);
    DongTaffyNode boxes[4];
    for (int i = 0; i < 4; i++) boxes[i] = dong_taffy_new_leaf(tree, &boxs);
    DongTaffyNode af_grid = dong_taffy_new_with_children(tree, &afs, boxes, 4);
    CHECK(dong_taffy_compute_layout(tree, af_grid, 320.0f, 300.0f) == DONG_TAFFY_OK);
    DongTaffyLayout lb3;
    CHECK(dong_taffy_get_layout(tree, boxes[3], &lb3) == DONG_TAFFY_OK);
    CHECK_NEAR(lb3.location.x, 0.0f);
    CHECK_NEAR(lb3.location.y, 20.0f);

    dong_taffy_destroy(tree);
}

static void test_aspect_ratio_and_abspos(void) {
    DongTaffyTree* tree = dong_taffy_create();
    dong_taffy_set_rounding(tree, 0);

    DongTaffyStyle roots;
    dong_taffy_style_init(&roots);
    roots.display = DONG_TAFFY_DISPLAY_FLEX;
    roots.align_items = DONG_TAFFY_ALIGN_ITEMS_FLEX_START;
    roots.position = DONG_TAFFY_POSITION_RELATIVE;
    roots.size.width = dong_taffy_px(400.0f);
    roots.size.height = dong_taffy_px(300.0f);

    /* Aspect ratio 16:9 with width 320 -> height 180. */
    DongTaffyStyle ars;
    dong_taffy_style_init(&ars);
    ars.size.width = dong_taffy_px(320.0f);
    ars.aspect_ratio = 16.0f / 9.0f;
    DongTaffyNode ar = dong_taffy_new_leaf(tree, &ars);

    /* Position: absolute pinned right=10, bottom=20, 60x40. */
    DongTaffyStyle abss;
    dong_taffy_style_init(&abss);
    abss.position = DONG_TAFFY_POSITION_ABSOLUTE;
    abss.inset.right = dong_taffy_px(10.0f);
    abss.inset.bottom = dong_taffy_px(20.0f);
    abss.size.width = dong_taffy_px(60.0f);
    abss.size.height = dong_taffy_px(40.0f);
    DongTaffyNode abs_node = dong_taffy_new_leaf(tree, &abss);

    DongTaffyNode children[2] = {ar, abs_node};
    DongTaffyNode root = dong_taffy_new_with_children(tree, &roots, children, 2);

    CHECK(dong_taffy_compute_layout(tree, root, 400.0f, 300.0f) == DONG_TAFFY_OK);
    DongTaffyLayout lar, labs;
    CHECK(dong_taffy_get_layout(tree, ar, &lar) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, abs_node, &labs) == DONG_TAFFY_OK);

    CHECK_NEAR(lar.size.width, 320.0f);
    CHECK_NEAR(lar.size.height, 180.0f);
    CHECK_NEAR(labs.location.x, 330.0f);
    CHECK_NEAR(labs.location.y, 240.0f);
    CHECK_NEAR(labs.size.width, 60.0f);
    CHECK_NEAR(labs.size.height, 40.0f);

    /* Also verify repeat(auto-fit, ...) collapses empty tracks and explicit grid_template_rows. */
    DongTaffyTrackSizing fit_tracks[1] = {
        dong_taffy_track_minmax(dong_taffy_bound_px(100.0f), dong_taffy_bound_fr(1.0f)),
    };
    DongTaffyGridTemplateComponent fit_cols[1] = {
        dong_taffy_grid_repeat_auto_fit(fit_tracks, 1),
    };
    DongTaffyGridTemplateComponent tpl_rows[2] = {
        dong_taffy_grid_single(dong_taffy_track_px(40.0f)),
        dong_taffy_grid_single(dong_taffy_track_min_content()),
    };
    DongTaffyStyle gfs;
    dong_taffy_style_init(&gfs);
    gfs.display = DONG_TAFFY_DISPLAY_GRID;
    gfs.size.width = dong_taffy_px(400.0f);
    gfs.grid_template_columns = fit_cols;
    gfs.grid_template_columns_len = 1;
    gfs.grid_template_rows = tpl_rows;
    gfs.grid_template_rows_len = 2;
    DongTaffyStyle item_s;
    dong_taffy_style_init(&item_s);
    item_s.size.height = dong_taffy_px(25.0f);
    DongTaffyNode g_only = dong_taffy_new_leaf(tree, &item_s);
    DongTaffyNode g_fit = dong_taffy_new_with_children(tree, &gfs, &g_only, 1);
    CHECK(dong_taffy_compute_layout(tree, g_fit, 400.0f, 300.0f) == DONG_TAFFY_OK);
    DongTaffyLayout lfit, lfit_grid;
    CHECK(dong_taffy_get_layout(tree, g_only, &lfit) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, g_fit, &lfit_grid) == DONG_TAFFY_OK);
    /* auto-fit collapses 3 empty tracks -> single track expands to full 400px;
     * explicit item height stays 25px while row 1 track height is 40px! */
    CHECK_NEAR(lfit.size.width, 400.0f);
    CHECK_NEAR(lfit.size.height, 25.0f);
    CHECK_NEAR(lfit_grid.size.height, 40.0f);

    /* Item with auto height stretches to fill the 40px row track. */
    item_s.size.height = dong_taffy_auto();
    CHECK(dong_taffy_set_style(tree, g_only, &item_s) == DONG_TAFFY_OK);
    CHECK(dong_taffy_compute_layout(tree, g_fit, 400.0f, 300.0f) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, g_only, &lfit) == DONG_TAFFY_OK);
    CHECK_NEAR(lfit.size.height, 40.0f);

    dong_taffy_destroy(tree);
}

static void test_dynamic_mutation_and_mark_dirty(void) {
    DongTaffyTree* tree = dong_taffy_create();
    dong_taffy_set_measure_fn(tree, measure_text_leaf);
    dong_taffy_set_rounding(tree, 0);

    TextLeaf txt = {"short", 10.0f, 20.0f, 0};
    DongTaffyStyle ts;
    dong_taffy_style_init(&ts);
    DongTaffyNode leaf = dong_taffy_new_leaf_with_context(tree, &ts, &txt);

    DongTaffyStyle sibs;
    dong_taffy_style_init(&sibs);
    sibs.size.height = dong_taffy_px(15.0f);
    DongTaffyNode sib = dong_taffy_new_leaf(tree, &sibs);

    DongTaffyStyle roots;
    dong_taffy_style_init(&roots);
    roots.display = DONG_TAFFY_DISPLAY_FLEX;
    roots.flex_direction = DONG_TAFFY_FLEX_COLUMN;
    roots.size.width = dong_taffy_px(100.0f);
    DongTaffyNode root = dong_taffy_new_with_children(tree, &roots, &leaf, 1);
    CHECK(dong_taffy_add_child(tree, root, sib) == DONG_TAFFY_OK);

    CHECK(dong_taffy_compute_layout(tree, root, 100.0f, NAN) == DONG_TAFFY_OK);
    DongTaffyLayout lsib;
    CHECK(dong_taffy_get_layout(tree, sib, &lsib) == DONG_TAFFY_OK);
    CHECK_NEAR(lsib.location.y, 20.0f);

    /* Clean relayout should not re-measure. */
    int calls_before = txt.measure_calls;
    int dirty = 1;
    CHECK(dong_taffy_is_dirty(tree, root, &dirty) == DONG_TAFFY_OK && dirty == 0);
    CHECK(dong_taffy_compute_layout(tree, root, 100.0f, NAN) == DONG_TAFFY_OK);
    CHECK(txt.measure_calls == calls_before);

    /* Mutate leaf text & mark_dirty -> sibling moves down. */
    txt.text = "one two three four five";
    CHECK(dong_taffy_mark_dirty(tree, leaf) == DONG_TAFFY_OK);
    CHECK(dong_taffy_is_dirty(tree, root, &dirty) == DONG_TAFFY_OK && dirty == 1);
    CHECK(dong_taffy_compute_layout(tree, root, 100.0f, NAN) == DONG_TAFFY_OK);
    CHECK(txt.measure_calls > calls_before);
    CHECK(dong_taffy_get_layout(tree, sib, &lsib) == DONG_TAFFY_OK);
    CHECK(lsib.location.y >= 60.0f);

    /* insert_child_at, remove_child, set_children mutations. */
    DongTaffyNode extra = dong_taffy_new_leaf(tree, &sibs);
    CHECK(dong_taffy_insert_child_at(tree, root, 0, extra) == DONG_TAFFY_OK);
    CHECK(dong_taffy_compute_layout(tree, root, 100.0f, NAN) == DONG_TAFFY_OK);
    DongTaffyLayout lex, lleaf;
    CHECK(dong_taffy_get_layout(tree, extra, &lex) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, leaf, &lleaf) == DONG_TAFFY_OK);
    CHECK_NEAR(lex.location.y, 0.0f);
    CHECK_NEAR(lleaf.location.y, 15.0f);

    CHECK(dong_taffy_remove_child(tree, root, extra) == DONG_TAFFY_OK);
    CHECK(dong_taffy_compute_layout(tree, root, 100.0f, NAN) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, leaf, &lleaf) == DONG_TAFFY_OK);
    CHECK_NEAR(lleaf.location.y, 0.0f);

    DongTaffyNode reordered[2] = {sib, extra};
    CHECK(dong_taffy_set_children(tree, root, reordered, 2) == DONG_TAFFY_OK);
    CHECK(dong_taffy_compute_layout(tree, root, 100.0f, NAN) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, sib, &lsib) == DONG_TAFFY_OK);
    CHECK(dong_taffy_get_layout(tree, extra, &lex) == DONG_TAFFY_OK);
    CHECK_NEAR(lsib.location.y, 0.0f);
    CHECK_NEAR(lex.location.y, 15.0f);

    dong_taffy_destroy(tree);
}

int main(void) {
    test_safety_and_handles();
    test_flex_row_col_wrap_gap_grow();
    test_block_and_overflow_content_size();
    test_grid_and_nested_wrapped_text();
    test_aspect_ratio_and_abspos();
    test_dynamic_mutation_and_mark_dirty();

    if (g_failures == 0) {
        printf("PASS: all dong_taffy tests succeeded\n");
        return 0;
    }
    fprintf(stderr, "FAILED: %d assertion(s)\n", g_failures);
    return 1;
}
