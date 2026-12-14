/*
 * app_config.h — 全局编译期配置（纯宏，无 LVGL / 无硬件依赖）
 *
 * 所有跨模块共享的几何、时序、电源、串口参数集中在此，
 * 函数体内不允许再出现字面量。
 */
#ifndef CORE_APP_CONFIG_H
#define CORE_APP_CONFIG_H

/* ── 显示几何 ─────────────────────────────────────────────────────────────── */
#define APP_SCREEN_PX            360                 /* 圆形屏边长（宽=高） */
#define APP_SCREEN_MAX_COORD     (APP_SCREEN_PX - 1) /* 359，最大像素坐标 */
#define APP_SCREEN_CENTER_X      (APP_SCREEN_PX / 2) /* 180 */
#define APP_SCREEN_CENTER_Y      (APP_SCREEN_PX / 2) /* 180 */
#define APP_SCREEN_USABLE_RADIUS 172.0f              /* 圆形可视区半径 */
#define APP_COLOR_DEPTH_BITS     16                  /* RGB565 */
#define APP_BYTES_PER_PIXEL      (APP_COLOR_DEPTH_BITS / 8)

/* ── 主循环 / 通用时序 ────────────────────────────────────────────────────── */
#define APP_MAIN_LOOP_DELAY_MS       5u    /* loop() 亮屏最小休眠间隔 */
#define APP_MAIN_LOOP_MAX_DELAY_MS   30u   /* loop() 亮屏空闲最大休眠间隔 */
#define APP_MAIN_LOOP_SLEEP_DELAY_MS 50u   /* loop() 息屏休眠间隔（兼顾 ≤50ms 触摸唤醒） */
#define APP_BOOT_DELAY_MS        200u      /* setup() 上电等待 */
#define APP_SERIAL_BAUD          115200u
#define APP_GAME_TICK_MS         16u       /* ~60fps 逻辑帧 */
#define APP_VIDEO_FRAME_MS       42u       /* ~24fps 视频帧 */
#define APP_VIDEO_RETRY_MS       500u      /* 视频不可用时的重试周期 */

/* ── 屏幕导航 ─────────────────────────────────────────────────────────────── */
#define APP_NAV_ANIM_MS          500u      /* 滑动切屏动画时长 */
#define APP_NAV_ANIM_DELAY_MS    0u

/* ── 背光 / 省电 ──────────────────────────────────────────────────────────── */
#define APP_SCREEN_IDLE_TIMEOUT_MS (30u * 1000u) /* 无触摸多久后息屏 */
#define APP_BACKLIGHT_BRIGHTNESS   100u          /* 默认亮度 0-100 */
#define APP_CPU_FREQ_ACTIVE_MHZ    240u          /* 亮屏 CPU 频率 */
#define APP_CPU_FREQ_SLEEP_MHZ     80u           /* 息屏降频（保持 APB 80MHz，BLE/USB/I2C 正常） */
#define APP_TOUCH_IDLE_POLL_MS     150u          /* 亮屏无 INT 时的兜底 I2C 轮询间隔 */
#define APP_TOUCH_SLEEP_POLL_MS    250u          /* 息屏无 INT 时的兜底 I2C 轮询间隔 */

/* ── 显示面板 / 触摸总线 ──────────────────────────────────────────────────── */
#define APP_QSPI_FREQ_HZ         (50u * 1000u * 1000u)
#define APP_TOUCH_I2C_FREQ_HZ    400000u
#define APP_LV_DRAW_CACHE_ROWS   24u       /* LVGL 双缓冲单块行数（2×24 = 34.5KB，较原 72 行单缓冲省 17.3KB 内部 RAM 且 DMA/CPU 并行） */

/* ── BLE 数据链路 ─────────────────────────────────────────────────────────── */
#define APP_BLE_REFRESH_MS      1000u              /* 屏幕刷新周期（倒计时/过期回落） */
#define APP_BLE_STALE_MS        (90u * 1000u)      /* 超过此时长未更新视为断链 */
#define APP_TEXT_WAITING_BLE    "Waiting for BLE"

/* ── SD / TF 卡 ───────────────────────────────────────────────────────────── */
#define APP_SD_BUS_WIDTH         4u
#define APP_KILOBYTE             1024u
#define APP_MEGABYTE             (APP_KILOBYTE * APP_KILOBYTE)

#endif /* CORE_APP_CONFIG_H */
