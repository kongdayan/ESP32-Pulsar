/*
 * usage_face.c — 见 usage_face.h。原 screen_codex_usage.c 的绘制逻辑搬到这里，
 * 唯一变化是把「读哪个 provider 的槽 / 显示什么标题」参数化。
 *
 * 性能优化：
 * 1. 静态几何 LUT（148 外圈刻度 + 6 边形徽标顶点）只计算一次，消除每帧 1500+ 次 sinf/cosf。
 * 2. 脏状态快照：on_refresh 仅在展示数据/文案/主题实际变化时按区域局部 invalidate，
 *    避免倒计时（分钟粒度）期间每秒无效全屏重绘。
 * 3. 条带裁剪（dc->clip_area）+ 提升 draw_dsc 初始化出循环，跳过不在当前条带内的元素。
 */
#include "usage_face.h"

#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "ui_math.h"
#include "usage_face_layout.h"
#include "watchface.h"

/* 徽标内部小点（相对 MARK 中心的绝对坐标） */
static const int16_t k_wf_mark_dots[WF_MARK_DOT_COUNT][2] = {
    {  94, 57 }, {  98, 61 }, { 102, 65 }, {  98, 69 },
    {  94, 73 }, { 110, 73 }, { 114, 73 }, { 118, 73 },
};

/* 编译期外圈 148 刻度与 6 边形徽标常量表（位于 Flash .rodata，0 RAM 占用，0 运行期 sinf/cosf） */
static const lv_point_t k_wf_tick_pts[WF_TICK_COUNT] = {
    {351,180}, {350,187}, {350,194}, {349,201}, {348,208}, {347,216}, {345,223}, {343,230},
    {341,236}, {338,243}, {335,250}, {332,256}, {329,263}, {325,269}, {321,275}, {317,281},
    {313,287}, {308,292}, {303,298}, {298,303}, {292,308}, {287,313}, {281,317}, {275,321},
    {269,325}, {263,329}, {256,332}, {250,335}, {243,338}, {236,341}, {230,343}, {223,345},
    {216,347}, {208,348}, {201,349}, {194,350}, {187,350}, {180,351}, {173,350}, {166,350},
    {159,349}, {152,348}, {144,347}, {137,345}, {130,343}, {124,341}, {117,338}, {110,335},
    {104,332}, { 97,329}, { 91,325}, { 85,321}, { 79,317}, { 73,313}, { 68,308}, { 62,303},
    { 57,298}, { 52,292}, { 47,287}, { 43,281}, { 39,275}, { 35,269}, { 31,263}, { 28,256},
    { 25,250}, { 22,243}, { 19,236}, { 17,230}, { 15,223}, { 13,216}, { 12,208}, { 11,201},
    { 10,194}, { 10,187}, {  9,180}, { 10,173}, { 10,166}, { 11,159}, { 12,152}, { 13,144},
    { 15,137}, { 17,130}, { 19,124}, { 22,117}, { 25,110}, { 28,104}, { 31, 97}, { 35, 91},
    { 39, 85}, { 43, 79}, { 47, 73}, { 52, 68}, { 57, 62}, { 62, 57}, { 68, 52}, { 73, 47},
    { 79, 43}, { 85, 39}, { 91, 35}, { 97, 31}, {104, 28}, {110, 25}, {117, 22}, {124, 19},
    {130, 17}, {137, 15}, {144, 13}, {152, 12}, {159, 11}, {166, 10}, {173, 10}, {180,  9},
    {187, 10}, {194, 10}, {201, 11}, {208, 12}, {216, 13}, {223, 15}, {230, 17}, {236, 19},
    {243, 22}, {250, 25}, {256, 28}, {263, 31}, {269, 35}, {275, 39}, {281, 43}, {287, 47},
    {292, 52}, {298, 57}, {303, 62}, {308, 68}, {313, 73}, {317, 79}, {321, 85}, {325, 91},
    {329, 97}, {332,104}, {335,110}, {338,117}, {341,124}, {343,130}, {345,137}, {347,144},
    {348,152}, {349,159}, {350,166}, {350,173},
};

static const lv_point_t k_wf_mark_hex[WF_MARK_SIDES] = {
    {119, 75}, {102, 85}, { 85, 75}, { 85, 56}, {102, 45}, {119, 55},
};

static uint32_t role_color(const usage_face_t *face, ui_color_role_t role)
{
    return ui_theme_color(face->theme, role);
}

/* ── 裁剪判定 ─────────────────────────────────────────────────────────────── */

static bool clip_intersects_y(const lv_draw_ctx_t *dc, int y1, int y2)
{
    return !(y2 < dc->clip_area->y1 || y1 > dc->clip_area->y2);
}

static bool clip_intersects_area(const lv_draw_ctx_t *dc, int x1, int y1, int x2, int y2)
{
    return !(x2 < dc->clip_area->x1 || x1 > dc->clip_area->x2 ||
             y2 < dc->clip_area->y1 || y1 > dc->clip_area->y2);
}

static bool point_inside_inner_circle(int x, int y)
{
    const int dx = x - APP_SCREEN_CENTER_X;
    const int dy = y - APP_SCREEN_CENTER_Y;
    return (dx * dx + dy * dy) < (WF_INNER_SAFE_RADIUS * WF_INNER_SAFE_RADIUS);
}

/* clip_area 四个角都在外环内侧安全圆内 → 既不会碰到外环也不会碰到 148 个外圈刻度 */
static bool clip_strictly_inside_ring(const lv_draw_ctx_t *dc)
{
    const lv_area_t *c = dc->clip_area;
    return point_inside_inner_circle(c->x1, c->y1) &&
           point_inside_inner_circle(c->x2, c->y1) &&
           point_inside_inner_circle(c->x1, c->y2) &&
           point_inside_inner_circle(c->x2, c->y2);
}

/* ── 快照与局部刷新 ───────────────────────────────────────────────────────── */

static void build_snapshot(const usage_face_t *face, uint32_t now_ms, usage_face_snapshot_t *out)
{
    usage_data_t usage;
    const bool live = usage_store_get(face->provider, &usage) && usage.valid &&
                      !usage_is_stale(&usage, now_ms, APP_BLE_STALE_MS);

    out->valid       = true;
    out->live        = live;
    out->current_pct = live ? usage.current_used_pct : 0;
    out->weekly_pct  = live ? usage.weekly_used_pct : 0;
    out->theme       = face->theme;

    if (live) {
        usage_format_countdown(usage_countdown_s(&usage, now_ms),
                               out->current_reset, sizeof(out->current_reset));
        usage_format_weekly(usage.weekly_reset_label,
                            out->weekly_reset, sizeof(out->weekly_reset));
    } else {
        snprintf(out->current_reset, sizeof(out->current_reset), "%s", APP_TEXT_WAITING_BLE);
        snprintf(out->weekly_reset, sizeof(out->weekly_reset), "%s", APP_TEXT_WAITING_BLE);
    }
}

static void invalidate_rect(lv_obj_t *panel, int x1, int y1, int x2, int y2)
{
    const lv_area_t area = { (lv_coord_t)x1, (lv_coord_t)y1, (lv_coord_t)x2, (lv_coord_t)y2 };
    lv_obj_invalidate_area(panel, &area);
}

static void invalidate_section_pct(lv_obj_t *panel, int pct_y, int prog_y, int prog_rows)
{
    const int pct_y2 = pct_y + (WF_GLYPH_ROWS - 1) * WF_PERCENT_DIGIT_STEP + WF_PERCENT_DOT_R;
    invalidate_rect(panel,
                    WF_PERCENT_RIGHT_X - WF_PERCENT_MAX_W, pct_y - WF_PERCENT_DOT_R,
                    WF_PERCENT_RIGHT_X + WF_PERCENT_DOT_R, pct_y2);

    const int prog_x2 = WF_PROGRESS_X + (WF_PROGRESS_DOTS - 1) * WF_PROGRESS_SPACING +
                        WF_PROGRESS_DOT_R;
    const int prog_y2 = prog_y + (prog_rows - 1) * WF_PROGRESS_SPACING + WF_PROGRESS_DOT_R;
    invalidate_rect(panel,
                    WF_PROGRESS_X - WF_PROGRESS_DOT_R, prog_y - WF_PROGRESS_DOT_R,
                    prog_x2, prog_y2);
}

static void invalidate_reset_text(lv_obj_t *panel, int y)
{
    invalidate_rect(panel, WF_RESET_TEXT_X1, y, WF_RESET_TEXT_X2, y + WF_RESET_TEXT_H);
}

static void invalidate_status_text(lv_obj_t *panel)
{
    const int y2 = WF_AGENT_TEXT_Y + (WF_GLYPH_ROWS - 1) * WF_AGENT_TEXT_STEP +
                   WF_AGENT_TEXT_DOT_R;
    invalidate_rect(panel,
                    WF_AGENT_TEXT_X - WF_AGENT_TEXT_DOT_R,
                    WF_AGENT_TEXT_Y - WF_AGENT_TEXT_DOT_R,
                    WF_AGENT_TEXT_X + WF_AGENT_STATUS_MAX_W, y2);
}

static void on_gesture(lv_event_t *e)
{
    usage_face_t *face = (usage_face_t *)lv_event_get_user_data(e);
    if (face == NULL) return;

    const lv_dir_t raw = ui_nav_raw_gesture(e);
    if (raw == LV_DIR_NONE) return;

    /* 上下滑动：切换深浅色主题 */
    if (raw == LV_DIR_TOP || raw == LV_DIR_BOTTOM) {
        face->theme = ui_theme_toggle(face->theme);
        face->last.valid = false;
        if (face->panel != NULL) lv_obj_invalidate(face->panel);
        return;
    }

    (void)ui_nav_go(face->screen_id, ui_nav_dir_from_lv(raw));
}

static void on_screen_loaded(lv_event_t *e)
{
    usage_face_t *face = (usage_face_t *)lv_event_get_user_data(e);
    if (face == NULL) return;
    face->last.valid = false;
}

/* ── 基础绘制 ─────────────────────────────────────────────────────────────── */

static void init_dot_dsc(lv_draw_rect_dsc_t *dsc, uint32_t color, lv_opa_t opa)
{
    lv_draw_rect_dsc_init(dsc);
    dsc->radius = LV_RADIUS_CIRCLE;
    dsc->bg_color = lv_color_hex(color);
    dsc->bg_opa = opa;
}

static void draw_dot_fast(lv_draw_ctx_t *dc, const lv_draw_rect_dsc_t *dsc, int x, int y, int r)
{
    if (!clip_intersects_area(dc, x - r, y - r, x + r, y + r)) return;
    const lv_area_t area = { (lv_coord_t)(x - r), (lv_coord_t)(y - r),
                             (lv_coord_t)(x + r), (lv_coord_t)(y + r) };
    lv_draw_rect(dc, dsc, &area);
}

static void draw_dot(lv_draw_ctx_t *dc, int x, int y, int r, uint32_t color, lv_opa_t opa)
{
    if (!clip_intersects_area(dc, x - r, y - r, x + r, y + r)) return;
    lv_draw_rect_dsc_t dsc;
    init_dot_dsc(&dsc, color, opa);
    const lv_area_t area = { (lv_coord_t)(x - r), (lv_coord_t)(y - r),
                             (lv_coord_t)(x + r), (lv_coord_t)(y + r) };
    lv_draw_rect(dc, &dsc, &area);
}

static void draw_line(lv_draw_ctx_t *dc, int x1, int y1, int x2, int y2, int w,
                      uint32_t color, lv_opa_t opa)
{
    const int min_x = (x1 < x2 ? x1 : x2) - w;
    const int max_x = (x1 > x2 ? x1 : x2) + w;
    const int min_y = (y1 < y2 ? y1 : y2) - w;
    const int max_y = (y1 > y2 ? y1 : y2) + w;
    if (!clip_intersects_area(dc, min_x, min_y, max_x, max_y)) return;

    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.color = lv_color_hex(color);
    dsc.opa = opa;
    dsc.width = w;
    dsc.round_start = 1;
    dsc.round_end = 1;
    const lv_point_t p1 = { (lv_coord_t)x1, (lv_coord_t)y1 };
    const lv_point_t p2 = { (lv_coord_t)x2, (lv_coord_t)y2 };
    lv_draw_line(dc, &dsc, &p1, &p2);
}

static void draw_rect(lv_draw_ctx_t *dc, int x1, int y1, int x2, int y2,
                      int radius, uint32_t color, lv_opa_t opa)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.radius = radius;
    dsc.bg_color = lv_color_hex(color);
    dsc.bg_opa = opa;
    const lv_area_t area = { (lv_coord_t)x1, (lv_coord_t)y1, (lv_coord_t)x2, (lv_coord_t)y2 };
    lv_draw_rect(dc, &dsc, &area);
}

/* ── 点阵文本 ─────────────────────────────────────────────────────────────── */

static void draw_dot_text(lv_draw_ctx_t *dc, const char *text, int x, int y,
                          int step, int r, uint32_t color, lv_opa_t opa)
{
    const int text_y2 = y + (WF_GLYPH_ROWS - 1) * step + r;
    if (!clip_intersects_y(dc, y - r, text_y2)) return;

    const int adv = wf_glyph_advance(step);
    const int glyph_span = (WF_GLYPH_COLS - 1) * step + r;
    lv_draw_rect_dsc_t dsc;
    init_dot_dsc(&dsc, color, opa);

    for (const char *p = text; *p != '\0'; p++) {
        if (x - r > dc->clip_area->x2) break;
        if (x + glyph_span >= dc->clip_area->x1) {
            const uint8_t *glyph = wf_glyph_for(*p);
            for (int row = 0; row < WF_GLYPH_ROWS; row++) {
                const uint8_t bits = glyph[row];
                if (bits == 0u) continue;
                const int py = y + row * step;
                if (!clip_intersects_y(dc, py - r, py + r)) continue;
                for (int col = 0; col < WF_GLYPH_COLS; col++) {
                    if (wf_glyph_pixel(glyph, row, col)) {
                        draw_dot_fast(dc, &dsc, x + col * step, py, r);
                    }
                }
            }
        }
        x += adv;
    }
}

static void draw_right_percent(lv_draw_ctx_t *dc, int pct, int right_x, int y,
                               uint32_t color, lv_opa_t opa)
{
    const int max_y2 = y + (WF_GLYPH_ROWS - 1) * WF_PERCENT_DIGIT_STEP + WF_PERCENT_DOT_R;
    if (!clip_intersects_area(dc, right_x - WF_PERCENT_MAX_W, y - WF_PERCENT_DOT_R,
                              right_x + WF_PERCENT_DOT_R, max_y2)) {
        return;
    }

    char digits[WF_DIGIT_BUFFER];
    snprintf(digits, sizeof(digits), WF_DIGIT_TEXT_FMT, pct);

    const int digits_w = wf_dot_text_width(digits, WF_PERCENT_DIGIT_STEP);
    const int pct_w = wf_dot_text_width(WF_TEXT_PERCENT, WF_PERCENT_SIGN_STEP);
    const int x = right_x - digits_w - WF_PERCENT_GAP - pct_w;

    draw_dot_text(dc, digits, x, y, WF_PERCENT_DIGIT_STEP, WF_PERCENT_DOT_R, color, opa);
    draw_dot_text(dc, WF_TEXT_PERCENT, x + digits_w + WF_PERCENT_GAP, y + WF_PERCENT_SIGN_Y_OFF,
                  WF_PERCENT_SIGN_STEP, WF_PERCENT_DOT_R, color, opa);
}

static void draw_dotted_hline(lv_draw_ctx_t *dc, int x1, int x2, int y,
                              uint32_t color, lv_opa_t opa)
{
    if (!clip_intersects_area(dc, x1 - WF_DIVIDER_DOT_R, y - WF_DIVIDER_DOT_R,
                              x2 + WF_DIVIDER_DOT_R, y + WF_DIVIDER_DOT_R)) {
        return;
    }

    lv_draw_rect_dsc_t dsc;
    init_dot_dsc(&dsc, color, opa);
    for (int x = x1; x <= x2; x += WF_DIVIDER_STEP) {
        draw_dot_fast(dc, &dsc, x, y, WF_DIVIDER_DOT_R);
    }
}

/* ── 表盘装饰 ─────────────────────────────────────────────────────────────── */

static lv_opa_t tick_opa(const usage_face_t *face)
{
    return ui_theme_is_light(face->theme) ? WF_TICK_OPA_LIGHT : WF_TICK_OPA_DARK;
}

static lv_opa_t divider_opa(const usage_face_t *face)
{
    return ui_theme_is_light(face->theme) ? WF_DIVIDER_OPA_LIGHT : WF_DIVIDER_OPA_DARK;
}

static void draw_outer_ticks(lv_draw_ctx_t *dc, const usage_face_t *face)
{
    const uint32_t tick = role_color(face, UI_ROLE_TICK);
    const uint32_t hot = role_color(face, UI_ROLE_TICK_HOT);

    lv_draw_rect_dsc_t tick_dsc;
    init_dot_dsc(&tick_dsc, tick, tick_opa(face));
    for (int i = 0; i < WF_TICK_COUNT; i++) {
        draw_dot_fast(dc, &tick_dsc, k_wf_tick_pts[i].x, k_wf_tick_pts[i].y, WF_TICK_DOT_R);
    }

    draw_line(dc, WF_HOT_CENTER - WF_HOT_LINE_HALF, WF_HOT_TOP_Y,
              WF_HOT_CENTER + WF_HOT_LINE_HALF, WF_HOT_TOP_Y,
              WF_HOT_LINE_WIDTH, hot, LV_OPA_COVER);
    draw_line(dc, WF_HOT_CENTER - WF_HOT_LINE_HALF, WF_HOT_BOTTOM_Y,
              WF_HOT_CENTER + WF_HOT_LINE_HALF, WF_HOT_BOTTOM_Y,
              WF_HOT_LINE_WIDTH, hot, LV_OPA_COVER);
    draw_line(dc, WF_HOT_EDGE_NEAR, WF_HOT_SIDE_Y,
              WF_HOT_EDGE_NEAR + WF_HOT_LINE_LEN, WF_HOT_SIDE_Y,
              WF_HOT_LINE_WIDTH, hot, LV_OPA_COVER);
    draw_line(dc, WF_HOT_EDGE_FAR, WF_HOT_SIDE_Y,
              WF_HOT_EDGE_FAR + WF_HOT_LINE_LEN, WF_HOT_SIDE_Y,
              WF_HOT_LINE_WIDTH, hot, LV_OPA_COVER);
}

/* 通用 provider 徽标：六边形底 + 内部小点（沿用旧版 Codex 标志的几何） */
static void draw_provider_mark(lv_draw_ctx_t *dc, const usage_face_t *face)
{
    const int half = (int)WF_MARK_RADIUS + WF_MARK_BBOX_PAD;
    if (!clip_intersects_area(dc, WF_MARK_CX - half, WF_MARK_CY - half,
                              WF_MARK_CX + half, WF_MARK_CY + half)) {
        return;
    }

    lv_draw_rect_dsc_t fill;
    lv_draw_rect_dsc_init(&fill);
    fill.bg_color = lv_color_hex(role_color(face, UI_ROLE_MARK));
    fill.bg_opa = LV_OPA_COVER;
    lv_draw_polygon(dc, &fill, k_wf_mark_hex, WF_MARK_SIDES);

    lv_draw_rect_dsc_t dot_dsc;
    init_dot_dsc(&dot_dsc, role_color(face, UI_ROLE_ON_MARK), LV_OPA_COVER);
    for (int i = 0; i < WF_MARK_DOT_COUNT; i++) {
        draw_dot_fast(dc, &dot_dsc, k_wf_mark_dots[i][0], k_wf_mark_dots[i][1], WF_MARK_DOT_R);
    }
}

static void draw_clock_icon(lv_draw_ctx_t *dc, const usage_face_t *face, int x, int y)
{
    const int span = WF_RESET_CLOCK_R + WF_RESET_CLOCK_W;
    if (!clip_intersects_area(dc, x - span, y - span, x + span, y + span)) return;

    const uint32_t color = role_color(face, UI_ROLE_RESET);

    lv_point_t center = { (lv_coord_t)x, (lv_coord_t)y };
    lv_draw_arc_dsc_t dsc;
    lv_draw_arc_dsc_init(&dsc);
    dsc.color = lv_color_hex(color);
    dsc.opa = LV_OPA_COVER;
    dsc.width = WF_RESET_CLOCK_W;
    dsc.rounded = 1;
    lv_draw_arc(dc, &dsc, &center, WF_RESET_CLOCK_R, WF_RING_START_DEG, WF_RING_END_DEG);

    draw_line(dc, x, y, x, y - WF_RESET_HOUR_LEN, WF_RESET_CLOCK_W, color, LV_OPA_COVER);
    draw_line(dc, x, y, x + WF_RESET_MIN_DX, y + WF_RESET_MIN_DY, WF_RESET_CLOCK_W, color,
              LV_OPA_COVER);
}

static void draw_centered_reset(lv_draw_ctx_t *dc, const usage_face_t *face,
                                const char *text, int y)
{
    draw_clock_icon(dc, face, WF_RESET_CLOCK_X, y + WF_RESET_CLOCK_Y_OFF);

    if (!clip_intersects_area(dc, WF_RESET_TEXT_X1, y, WF_RESET_TEXT_X2, y + WF_RESET_TEXT_H)) {
        return;
    }

    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.color = lv_color_hex(role_color(face, UI_ROLE_RESET));
    dsc.opa = LV_OPA_COVER;
    dsc.font = &lv_font_montserrat_16;
    dsc.align = LV_TEXT_ALIGN_LEFT;
    const lv_area_t area = { WF_RESET_TEXT_X1, (lv_coord_t)y,
                             WF_RESET_TEXT_X2, (lv_coord_t)(y + WF_RESET_TEXT_H) };
    lv_draw_label(dc, &dsc, &area, text, NULL);
}

static void draw_progress_dots(lv_draw_ctx_t *dc, int x, int y, int count, int active, int rows,
                               uint32_t active_color, uint32_t inactive_color)
{
    const int x2 = x + (count - 1) * WF_PROGRESS_SPACING + WF_PROGRESS_DOT_R;
    const int y2 = y + (rows - 1) * WF_PROGRESS_SPACING + WF_PROGRESS_DOT_R;
    if (!clip_intersects_area(dc, x - WF_PROGRESS_DOT_R, y - WF_PROGRESS_DOT_R, x2, y2)) return;

    lv_draw_rect_dsc_t dsc_on;
    lv_draw_rect_dsc_t dsc_off;
    init_dot_dsc(&dsc_on, active_color, LV_OPA_COVER);
    init_dot_dsc(&dsc_off, inactive_color, WF_PROGRESS_IDLE_OPA);

    for (int row = 0; row < rows; row++) {
        const int py = y + row * WF_PROGRESS_SPACING;
        if (!clip_intersects_y(dc, py - WF_PROGRESS_DOT_R, py + WF_PROGRESS_DOT_R)) continue;
        for (int i = 0; i < count; i++) {
            const bool on = (i < active);
            draw_dot_fast(dc, on ? &dsc_on : &dsc_off,
                          x + i * WF_PROGRESS_SPACING, py, WF_PROGRESS_DOT_R);
        }
    }
}

/* ── 整屏绘制 ─────────────────────────────────────────────────────────────── */

static void on_draw(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_DRAW_POST_BEGIN) return;

    usage_face_t *face = (usage_face_t *)lv_event_get_user_data(e);
    if (face == NULL) return;
    lv_draw_ctx_t *dc = lv_event_get_draw_ctx(e);

    /* 仅在无有效快照时重读 BLE 共享存储（5 个条带共用同一份快照） */
    if (!face->last.valid) {
        build_snapshot(face, (uint32_t)lv_tick_get(), &face->last);
    }

    const usage_face_snapshot_t *snap = &face->last;
    const bool inside_ring = clip_strictly_inside_ring(dc);

    if (inside_ring) {
        draw_rect(dc, dc->clip_area->x1, dc->clip_area->y1,
                  dc->clip_area->x2, dc->clip_area->y2, 0,
                  role_color(face, UI_ROLE_BG), LV_OPA_COVER);
    } else {
        draw_rect(dc, 0, 0, APP_SCREEN_MAX_COORD, APP_SCREEN_MAX_COORD, LV_RADIUS_CIRCLE,
                  role_color(face, UI_ROLE_BG), LV_OPA_COVER);

        lv_point_t center = { APP_SCREEN_CENTER_X, APP_SCREEN_CENTER_Y };
        lv_draw_arc_dsc_t ring;
        lv_draw_arc_dsc_init(&ring);
        ring.color = lv_color_hex(role_color(face, UI_ROLE_RING));
        ring.opa = LV_OPA_COVER;
        ring.width = WF_RING_WIDTH;
        ring.rounded = 1;
        lv_draw_arc(dc, &ring, &center, WF_RING_RADIUS, WF_RING_START_DEG, WF_RING_END_DEG);

        draw_outer_ticks(dc, face);
    }

    draw_dotted_hline(dc, WF_DIVIDER_1_X1, WF_DIVIDER_1_X2, WF_DIVIDER_1_Y,
                      role_color(face, UI_ROLE_TICK), divider_opa(face));
    draw_dotted_hline(dc, WF_DIVIDER_2_X1, WF_DIVIDER_2_X2, WF_DIVIDER_2_Y,
                      role_color(face, UI_ROLE_TICK), divider_opa(face));
    draw_dotted_hline(dc, WF_DIVIDER_3_X1, WF_DIVIDER_3_X2, WF_DIVIDER_3_Y,
                      role_color(face, UI_ROLE_TICK), divider_opa(face));

    draw_provider_mark(dc, face);
    draw_dot_text(dc, usage_provider_title(face->provider), WF_MARK_TEXT_X, WF_MARK_TEXT_Y,
                  WF_MARK_TEXT_STEP, WF_MARK_TEXT_DOT_R,
                  role_color(face, UI_ROLE_TEXT_PRIMARY), LV_OPA_COVER);

    draw_dot_text(dc, WF_TEXT_CURRENT, WF_SECTION_LABEL_X, WF_CURRENT_LABEL_Y,
                  WF_SECTION_LABEL_STEP, WF_SECTION_DOT_R, role_color(face, UI_ROLE_BLUE),
                  LV_OPA_COVER);
    draw_right_percent(dc, snap->current_pct, WF_PERCENT_RIGHT_X, WF_CURRENT_PERCENT_Y,
                       role_color(face, UI_ROLE_BLUE), LV_OPA_COVER);
    draw_progress_dots(dc, WF_PROGRESS_X, WF_CURRENT_PROGRESS_Y, WF_PROGRESS_DOTS,
                       wf_progress_steps(WF_PROGRESS_DOTS, snap->current_pct), WF_PROGRESS_ROWS,
                       role_color(face, UI_ROLE_BLUE), role_color(face, UI_ROLE_BLUE_DIM));
    draw_centered_reset(dc, face, snap->current_reset, WF_RESET_DAILY_Y);

    draw_dot_text(dc, WF_TEXT_WEEKLY, WF_SECTION_LABEL_X, WF_WEEKLY_LABEL_Y,
                  WF_SECTION_LABEL_STEP, WF_SECTION_DOT_R, role_color(face, UI_ROLE_GREEN),
                  LV_OPA_COVER);
    draw_right_percent(dc, snap->weekly_pct, WF_PERCENT_RIGHT_X, WF_WEEKLY_PERCENT_Y,
                       role_color(face, UI_ROLE_GREEN), LV_OPA_COVER);
    draw_progress_dots(dc, WF_PROGRESS_X, WF_WEEKLY_PROGRESS_Y, WF_PROGRESS_DOTS,
                       wf_progress_steps(WF_PROGRESS_DOTS, snap->weekly_pct),
                       WF_WEEKLY_PROGRESS_ROWS,
                       role_color(face, UI_ROLE_GREEN), role_color(face, UI_ROLE_GREEN_DIM));
    draw_centered_reset(dc, face, snap->weekly_reset, WF_RESET_WEEKLY_Y);

    draw_dot(dc, WF_AGENT_DOT_X, WF_AGENT_DOT_Y, WF_AGENT_DOT_R,
             role_color(face, UI_ROLE_GREEN), LV_OPA_COVER);
    draw_dot_text(dc, snap->live ? WF_TEXT_LINK_OK : WF_TEXT_OFFLINE,
                  WF_AGENT_TEXT_X, WF_AGENT_TEXT_Y,
                  WF_AGENT_TEXT_STEP, WF_AGENT_TEXT_DOT_R, role_color(face, UI_ROLE_GREEN),
                  LV_OPA_COVER);
}

/* ── 生命周期 ─────────────────────────────────────────────────────────────── */

void usage_face_refresh(usage_face_t *face)
{
    if (face == NULL || face->panel == NULL) return;
    face->last.valid = false;
    lv_obj_invalidate(face->panel);
}

static void on_refresh(lv_timer_t *timer)
{
    usage_face_t *face = (usage_face_t *)timer->user_data;
    if (face == NULL || face->panel == NULL) return;

    usage_face_snapshot_t next;
    build_snapshot(face, (uint32_t)lv_tick_get(), &next);

    if (!face->last.valid || face->last.theme != next.theme) {
        face->last = next;
        lv_obj_invalidate(face->panel);
        return;
    }

    const bool cur_pct_dirty = (face->last.current_pct != next.current_pct);
    const bool wk_pct_dirty  = (face->last.weekly_pct != next.weekly_pct);
    const bool cur_rst_dirty = (strcmp(face->last.current_reset, next.current_reset) != 0);
    const bool wk_rst_dirty  = (strcmp(face->last.weekly_reset, next.weekly_reset) != 0);
    const bool live_dirty    = (face->last.live != next.live);

    if (!cur_pct_dirty && !wk_pct_dirty && !cur_rst_dirty && !wk_rst_dirty && !live_dirty) {
        return;
    }

    face->last = next;
    if (cur_pct_dirty) {
        invalidate_section_pct(face->panel, WF_CURRENT_PERCENT_Y,
                               WF_CURRENT_PROGRESS_Y, WF_PROGRESS_ROWS);
    }
    if (cur_rst_dirty) invalidate_reset_text(face->panel, WF_RESET_DAILY_Y);
    if (wk_pct_dirty) {
        invalidate_section_pct(face->panel, WF_WEEKLY_PERCENT_Y,
                               WF_WEEKLY_PROGRESS_Y, WF_WEEKLY_PROGRESS_ROWS);
    }
    if (wk_rst_dirty) invalidate_reset_text(face->panel, WF_RESET_WEEKLY_Y);
    if (live_dirty) invalidate_status_text(face->panel);
}

void usage_face_init(usage_face_t *face, usage_provider_t provider, nav_screen_id_t screen_id)
{
    if (face == NULL) return;

    memset(&face->last, 0, sizeof(face->last));
    face->provider = provider;
    face->screen_id = screen_id;
    face->theme = UI_THEME_DARK;
    face->scr = NULL;
    face->panel = NULL;
    face->timer = NULL;

    face->binding.cb = on_refresh;
    face->binding.period_ms = APP_BLE_REFRESH_MS;
    face->binding.handle = &face->timer;
    face->binding.user_data = face;

    /* 这屏的手势要自己处理（上下滑 = 切主题），所以不挂通用导航回调，
     * 且回调必须挂在屏幕根对象上 —— LVGL 的 GESTURE 只会发给冒泡根。 */
    face->scr = ui_screen_create_ex(screen_id, false);
    ui_screen_set_bg(face->scr, role_color(face, UI_ROLE_BG));
    lv_obj_add_event_cb(face->scr, on_gesture, LV_EVENT_ALL, face);
    lv_obj_add_event_cb(face->scr, on_screen_loaded, LV_EVENT_SCREEN_LOADED, face);

    face->panel = ui_fullscreen_layer_create(face->scr, true);
    lv_obj_add_event_cb(face->panel, on_draw, LV_EVENT_ALL, face);

    ui_timer_attach(face->scr, &face->binding);
}

lv_obj_t **usage_face_ptr(usage_face_t *face)
{
    return (face != NULL) ? &face->scr : NULL;
}
