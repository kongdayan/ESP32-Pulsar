/*
 * power_mgmt.h — 息屏/唤醒状态机（纯逻辑，时间由外部注入，可单元测试）。
 *
 * hal/display.cpp 只负责把这里的决策落到背光硬件上。
 */
#ifndef CORE_POWER_MGMT_H
#define CORE_POWER_MGMT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t idle_timeout_ms;   /* 无触摸多久后息屏 */
    uint32_t last_activity_ms;  /* 最近一次触摸/点亮时刻 */
    bool     screen_on;
} power_state_t;

void power_state_init(power_state_t *state, uint32_t now_ms, uint32_t idle_timeout_ms);

bool power_state_is_on(const power_state_t *state);

/* 触摸事件：刷新活跃时间；若处于息屏则请求点亮背光。返回 true 表示需要 screen_switch(true) */
bool power_notify_touch(power_state_t *state, uint32_t now_ms);

/* 主循环周期调用：超时则请求熄灭背光。返回 true 表示需要 screen_switch(false) */
bool power_tick(power_state_t *state, uint32_t now_ms);

/* 背光已被外部改变（如 screen_switch）后同步状态。返回 true 表示状态发生了变化 */
bool power_set_screen_on(power_state_t *state, bool on, uint32_t now_ms);

/* 距离下次息屏的剩余毫秒；已息屏返回 0。用于测试与调试输出 */
uint32_t power_idle_remaining_ms(const power_state_t *state, uint32_t now_ms);

/* 主循环休眠策略：亮屏时将 lv_timer_handler 建议值夹紧在 [active_min, active_max]，息屏走 sleep_ms */
uint32_t power_loop_delay_ms(bool screen_on, uint32_t lv_next_ms,
                             uint32_t active_min_ms, uint32_t active_max_ms,
                             uint32_t sleep_ms);

/* 息屏降频 / 亮屏恢复主频策略 */
uint32_t power_target_cpu_mhz(bool screen_on, uint32_t active_mhz, uint32_t sleep_mhz);

/* 混合中断 + 低频兜底触摸轮询策略：
 * 有 INT 中断或手指持续按压时立即读 I2C；空闲释放态仅按兜底周期轮询，大幅削减无效 I2C 事务。 */
bool power_touch_should_poll(bool screen_on, bool was_pressed, bool irq_pending,
                             uint32_t now_ms, uint32_t last_poll_ms,
                             uint32_t active_fallback_ms, uint32_t sleep_fallback_ms);

#ifdef __cplusplus
}
#endif

#endif /* CORE_POWER_MGMT_H */
