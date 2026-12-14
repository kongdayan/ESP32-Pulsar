/*
 * screen_3dmodel.c — 3D 立方体交互屏。
 *
 * 性能优化：
 * 1. 静止时 on_tick 跳过重绘（0 FPS 替代 60 FPS 空转），zoom_label 仅在数值变化时更新。
 * 2. 投影与面排序在帧首缓存一次（5 条带共用），并用 dc->clip_area 裁剪面与缩放弧。
 * 3. 纯旋转期间仅局部 invalidate 新旧立方体包围盒并集，避免重绘标题/按钮/缩放弧。
 */
#include "ui.h"
#include "ui_screen.h"

#include <math.h>

#include "app_config.h"
#include "cube3d.h"
#include "model3d_layout.h"
#include "ui_math.h"

static lv_obj_t   *scr        = NULL;
static lv_obj_t   *model      = NULL;
static lv_obj_t   *zoom_label = NULL;
static lv_timer_t *ticker     = NULL;

static cube3d_state_t      state;   /* 初值由 cube3d_reset() 在屏幕首次创建时写入 */
static cube3d_point_t      cached_points[CUBE3D_VERTEX_COUNT];
static cube3d_face_order_t cached_order[CUBE3D_FACE_COUNT];
static bool                proj_valid    = false;
static int                 last_zoom_pct = -1;
static lv_area_t           last_cube_bbox;
static bool                has_cube_bbox = false;

/* 视图层输入状态 */
static bool        dragging      = false;
static bool        zooming       = false;
static bool        nav_candidate = false;
static lv_point_t  last_pt;
static lv_point_t  press_pt;

static void on_tick(lv_timer_t *t);

static const ui_timer_binding_t s_model_timer = {
    on_tick, APP_GAME_TICK_MS, &ticker, NULL,
};

static bool clip_intersects(const lv_draw_ctx_t *dc, int x1, int y1, int x2, int y2)
{
    return !(x2 < dc->clip_area->x1 || x1 > dc->clip_area->x2 ||
             y2 < dc->clip_area->y1 || y1 > dc->clip_area->y2);
}

static bool state_is_moving(void)
{
    return state.vel_x != 0.0f || state.vel_y != 0.0f || state.zoom_vel != 0.0f;
}

static void compute_cube_bbox(lv_area_t *out)
{
    lv_coord_t min_x = cached_points[0].x;
    lv_coord_t max_x = cached_points[0].x;
    lv_coord_t min_y = cached_points[0].y;
    lv_coord_t max_y = cached_points[0].y;

    for (int i = 1; i < CUBE3D_VERTEX_COUNT; i++) {
        if (cached_points[i].x < min_x) min_x = cached_points[i].x;
        if (cached_points[i].x > max_x) max_x = cached_points[i].x;
        if (cached_points[i].y < min_y) min_y = cached_points[i].y;
        if (cached_points[i].y > max_y) max_y = cached_points[i].y;
    }

    out->x1 = (lv_coord_t)ui_max_i(0, (int)min_x - M3D_BBOX_PAD);
    out->y1 = (lv_coord_t)ui_max_i(0, (int)min_y - M3D_BBOX_PAD);
    out->x2 = (lv_coord_t)ui_min_i(APP_SCREEN_MAX_COORD, (int)max_x + M3D_BBOX_PAD);
    out->y2 = (lv_coord_t)ui_min_i(APP_SCREEN_MAX_COORD, (int)max_y + M3D_BBOX_PAD);
}

static void ensure_projection(void)
{
    if (proj_valid) return;
    cube3d_project(&state, &k_cube3d_default_params, cached_points);
    cube3d_sort_faces(cached_points, cached_order);
    proj_valid = true;
}

static void invalidate_cube_area(bool include_zoom_rail)
{
    if (model == NULL) return;
    proj_valid = false;
    ensure_projection();

    lv_area_t cur_bbox;
    compute_cube_bbox(&cur_bbox);

    if (!has_cube_bbox) {
        last_cube_bbox = cur_bbox;
        has_cube_bbox = true;
        lv_obj_invalidate(model);
        return;
    }

    lv_area_t dirty = {
        (lv_coord_t)ui_min_i(last_cube_bbox.x1, cur_bbox.x1),
        (lv_coord_t)ui_min_i(last_cube_bbox.y1, cur_bbox.y1),
        (lv_coord_t)ui_max_i(last_cube_bbox.x2, cur_bbox.x2),
        (lv_coord_t)ui_max_i(last_cube_bbox.y2, cur_bbox.y2),
    };
    last_cube_bbox = cur_bbox;
    lv_obj_invalidate_area(model, &dirty);

    if (include_zoom_rail) {
        const lv_area_t rail = { M3D_RAIL_BBOX_X1, M3D_RAIL_BBOX_Y1,
                                 M3D_RAIL_BBOX_X2, M3D_RAIL_BBOX_Y2 };
        lv_obj_invalidate_area(model, &rail);
    }
}

static void update_zoom_label(void)
{
    if (zoom_label == NULL) return;

    const int pct = cube3d_zoom_percent(&k_cube3d_default_params, state.scale);
    if (pct == last_zoom_pct) return;
    last_zoom_pct = pct;

    char buf[M3D_ZOOM_BUF_SIZE];
    lv_snprintf(buf, sizeof(buf), M3D_ZOOM_FMT, pct);
    lv_label_set_text(zoom_label, buf);
}

static void draw_zoom_rail(lv_draw_ctx_t *dc)
{
    if (!clip_intersects(dc, M3D_RAIL_BBOX_X1, M3D_RAIL_BBOX_Y1,
                         M3D_RAIL_BBOX_X2, M3D_RAIL_BBOX_Y2)) {
        return;
    }

    const float pct = cube3d_zoom_ratio(&k_cube3d_default_params, state.scale);
    const float span = k_cube3d_default_params.arc_end_deg - k_cube3d_default_params.arc_start_deg;
    const float value_deg = k_cube3d_default_params.arc_start_deg + pct * span;

    const lv_point_t center = { (lv_coord_t)k_cube3d_default_params.center_x,
                                (lv_coord_t)k_cube3d_default_params.arc_center_y };

    lv_draw_arc_dsc_t rail;
    lv_draw_arc_dsc_init(&rail);
    rail.color = lv_color_hex(M3D_RAIL_COLOR);
    rail.opa = M3D_RAIL_OPA;
    rail.width = (uint16_t)k_cube3d_default_params.arc_rail_width;
    rail.rounded = M3D_ARC_ROUNDED;
    lv_draw_arc(dc, &rail, &center, (uint16_t)k_cube3d_default_params.arc_radius,
                (uint16_t)k_cube3d_default_params.arc_start_deg,
                (uint16_t)k_cube3d_default_params.arc_end_deg);

    lv_draw_arc_dsc_t fill;
    lv_draw_arc_dsc_init(&fill);
    fill.color = lv_color_hex(M3D_FILL_COLOR);
    fill.opa = M3D_FILL_OPA;
    fill.width = rail.width;
    fill.rounded = M3D_ARC_ROUNDED;
    lv_draw_arc(dc, &fill, &center, (uint16_t)k_cube3d_default_params.arc_radius,
                (uint16_t)k_cube3d_default_params.arc_start_deg, (uint16_t)value_deg);

    const float knob_deg = ui_deg_to_rad(value_deg);
    const lv_coord_t kx = (lv_coord_t)(k_cube3d_default_params.center_x +
                                       cosf(knob_deg) * k_cube3d_default_params.arc_radius);
    const lv_coord_t ky = (lv_coord_t)(k_cube3d_default_params.arc_center_y +
                                       sinf(knob_deg) * k_cube3d_default_params.arc_radius);
    const lv_coord_t knob = (lv_coord_t)k_cube3d_default_params.arc_knob_size;

    lv_draw_rect_dsc_t knob_dsc;
    lv_draw_rect_dsc_init(&knob_dsc);
    knob_dsc.radius = M3D_KNOB_RADIUS;
    knob_dsc.bg_color = lv_color_hex(M3D_KNOB_COLOR);
    knob_dsc.bg_opa = LV_OPA_COVER;
    const lv_area_t knob_area = { (lv_coord_t)(kx - knob), (lv_coord_t)(ky - knob),
                                  (lv_coord_t)(kx + knob), (lv_coord_t)(ky + knob) };
    lv_draw_rect(dc, &knob_dsc, &knob_area);
}

static void draw_cube(lv_draw_ctx_t *dc)
{
    ensure_projection();

    lv_draw_rect_dsc_t face_dsc;
    lv_draw_rect_dsc_init(&face_dsc);
    face_dsc.bg_opa = M3D_FACE_OPA;

    lv_draw_line_dsc_t edge_dsc;
    lv_draw_line_dsc_init(&edge_dsc);
    edge_dsc.color = lv_color_hex(M3D_EDGE_COLOR);
    edge_dsc.opa = M3D_EDGE_OPA;
    edge_dsc.width = M3D_EDGE_WIDTH;
    edge_dsc.round_start = M3D_ARC_ROUNDED;
    edge_dsc.round_end = M3D_ARC_ROUNDED;

    for (int i = 0; i < CUBE3D_FACE_COUNT; i++) {
        const int f = cached_order[i].idx;
        lv_point_t poly[CUBE3D_FACE_CORNERS];
        int min_x = cached_points[k_cube3d_faces[f][0]].x;
        int max_x = min_x;
        int min_y = cached_points[k_cube3d_faces[f][0]].y;
        int max_y = min_y;

        for (int j = 0; j < CUBE3D_FACE_CORNERS; j++) {
            const cube3d_point_t *pt = &cached_points[k_cube3d_faces[f][j]];
            poly[j].x = pt->x;
            poly[j].y = pt->y;
            if (pt->x < min_x) min_x = pt->x;
            if (pt->x > max_x) max_x = pt->x;
            if (pt->y < min_y) min_y = pt->y;
            if (pt->y > max_y) max_y = pt->y;
        }

        if (!clip_intersects(dc, min_x - M3D_EDGE_WIDTH, min_y - M3D_EDGE_WIDTH,
                             max_x + M3D_EDGE_WIDTH, max_y + M3D_EDGE_WIDTH)) {
            continue;
        }

        face_dsc.bg_color = lv_color_hex(k_cube3d_face_colors[f]);
        lv_draw_polygon(dc, &face_dsc, poly, CUBE3D_FACE_CORNERS);

        for (int j = 0; j < CUBE3D_FACE_CORNERS; j++) {
            lv_draw_line(dc, &edge_dsc, &poly[j], &poly[(j + 1) % CUBE3D_FACE_CORNERS]);
        }
    }
}

static void on_draw(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_DRAW_POST_BEGIN) return;
    lv_draw_ctx_t *dc = lv_event_get_draw_ctx(e);

    draw_zoom_rail(dc);
    draw_cube(dc);
}

static void on_input(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();

    lv_point_t pt = { 0, 0 };
    if (indev != NULL) lv_indev_get_point(indev, &pt);

    if (code == LV_EVENT_GESTURE) {
        const nav_dir_t dir = ui_nav_gesture_dir(e);
        if (nav_candidate) (void)ui_nav_go(NAV_SCREEN_MODEL3D, dir);
        return;
    }

    if (code == LV_EVENT_PRESSED) {
        zooming = cube3d_is_zoom_zone(&k_cube3d_default_params, pt.x, pt.y);
        nav_candidate = !zooming && cube3d_is_nav_zone(&k_cube3d_default_params, pt.x, pt.y);
        dragging = !nav_candidate;
        press_pt = pt;
        last_pt = pt;
        cube3d_stop_motion(&state);
        return;
    }

    if (code == LV_EVENT_PRESSING && dragging) {
        const int dx = pt.x - last_pt.x;
        const int dy = pt.y - last_pt.y;

        if (zooming) {
            cube3d_apply_zoom(&state, &k_cube3d_default_params, pt.x, pt.y);
            update_zoom_label();
        } else {
            cube3d_apply_rotate(&state, &k_cube3d_default_params, dx, dy);
        }

        last_pt = pt;
        invalidate_cube_area(zooming);
        return;
    }

    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (nav_candidate && code == LV_EVENT_RELEASED) {
            const int total_dx = pt.x - press_pt.x;
            const int total_dy = pt.y - press_pt.y;

            if (cube3d_is_nav_swipe(&k_cube3d_default_params, total_dx, total_dy)) {
                lv_indev_wait_release(indev);
                (void)ui_nav_go(NAV_SCREEN_MODEL3D,
                                (total_dx < 0) ? NAV_DIR_LEFT : NAV_DIR_RIGHT);
            }
        }

        dragging = false;
        zooming = false;
        nav_candidate = false;
    }
}

static void on_tick(lv_timer_t *t)
{
    LV_UNUSED(t);
    if (dragging || !state_is_moving()) return;

    const bool had_zoom = (state.zoom_vel != 0.0f);
    cube3d_tick_inertia(&state, &k_cube3d_default_params, dragging);
    update_zoom_label();
    invalidate_cube_area(had_zoom);
}

static void on_reset(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;

    cube3d_reset(&state, &k_cube3d_default_params);
    update_zoom_label();
    invalidate_cube_area(true);
}

void screen_3dmodel_init(void)
{
    /* 手势与拖拽都在 on_input 里统一处理，屏幕根对象不再挂导航 */
    cube3d_reset(&state, &k_cube3d_default_params);
    proj_valid    = false;
    has_cube_bbox = false;
    last_zoom_pct = -1;

    scr = ui_screen_create_ex(NAV_SCREEN_MODEL3D, false);
    ui_screen_set_bg(scr, M3D_BG_COLOR);
    ui_timer_attach(scr, &s_model_timer);

    model = ui_fullscreen_layer_create(scr, true);
    lv_obj_add_event_cb(model, on_draw, LV_EVENT_ALL, NULL);
    lv_obj_add_event_cb(model, on_input, LV_EVENT_ALL, NULL);

    (void)ui_label_create_aligned(scr, M3D_TITLE_TEXT, M3D_TEXT_COLOR, NULL,
                                  M3D_TITLE_X, M3D_TITLE_Y, LV_ALIGN_TOP_MID);
    /* 按钮上也挂 on_input：按住按钮拖动同样能旋转模型（与旧版一致） */
    lv_obj_t *reset_btn = ui_button_create(scr, M3D_RESET_TEXT, M3D_RESET_BTN_W, M3D_RESET_BTN_H,
                                           M3D_RESET_BTN_X, M3D_RESET_BTN_Y, LV_ALIGN_TOP_MID,
                                           on_reset);
    lv_obj_add_event_cb(reset_btn, on_input, LV_EVENT_ALL, NULL);

    zoom_label = ui_label_create_aligned(scr, "", M3D_TEXT_COLOR, &lv_font_montserrat_10,
                                         M3D_ZOOM_LABEL_X, M3D_ZOOM_LABEL_Y, LV_ALIGN_DEFAULT);
    update_zoom_label();
}

lv_obj_t **screen_3dmodel_get_ptr(void) { return &scr; }
