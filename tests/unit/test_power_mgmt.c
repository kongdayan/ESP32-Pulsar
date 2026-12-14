#include "minitest.h"

#include <stddef.h>

#include "app_config.h"
#include "power_mgmt.h"

#define T0        1000u
#define TIMEOUT   30000u

MT_TEST(test_power_init_starts_screen_on)
{
    power_state_t st;
    power_state_init(&st, T0, TIMEOUT);

    CHECK(power_state_is_on(&st));
    CHECK_EQ(st.idle_timeout_ms, TIMEOUT);
    CHECK_EQ(st.last_activity_ms, T0);
    CHECK_EQ(power_idle_remaining_ms(&st, T0), TIMEOUT);
}

MT_TEST(test_power_ticks_off_after_timeout)
{
    power_state_t st;
    power_state_init(&st, T0, TIMEOUT);

    CHECK_FALSE(power_tick(&st, T0 + TIMEOUT - 1u));
    CHECK(power_state_is_on(&st));

    /* 到期：请求熄屏，且只请求一次 */
    CHECK(power_tick(&st, T0 + TIMEOUT));
    CHECK_FALSE(power_state_is_on(&st));
    CHECK_FALSE(power_tick(&st, T0 + 10u * TIMEOUT));
}

MT_TEST(test_power_touch_defers_sleep)
{
    power_state_t st;
    power_state_init(&st, T0, TIMEOUT);

    CHECK_FALSE(power_tick(&st, T0 + 20000u));
    power_notify_touch(&st, T0 + 20000u);

    /* 触摸后重新计时 */
    CHECK_FALSE(power_tick(&st, T0 + 29999u));
    CHECK(power_tick(&st, T0 + 50000u));
}

MT_TEST(test_power_touch_wakes_screen)
{
    power_state_t st;
    power_state_init(&st, T0, TIMEOUT);

    CHECK(power_tick(&st, T0 + TIMEOUT)); /* 熄屏 */
    CHECK(power_notify_touch(&st, T0 + 40000u)); /* 需要点亮背光 */
    CHECK(power_state_is_on(&st));

    /* 已点亮时的触摸只刷新时间戳 */
    CHECK_FALSE(power_notify_touch(&st, T0 + 41000u));
}

MT_TEST(test_power_remaining_counts_down)
{
    power_state_t st;
    power_state_init(&st, T0, TIMEOUT);

    CHECK_EQ(power_idle_remaining_ms(&st, T0 + 10000u), TIMEOUT - 10000u);
    CHECK_EQ(power_idle_remaining_ms(&st, T0 + TIMEOUT), 0u);
    CHECK_EQ(power_idle_remaining_ms(&st, T0 + TIMEOUT + 999u), 0u);

    power_tick(&st, T0 + TIMEOUT);
    CHECK_EQ(power_idle_remaining_ms(&st, T0 + TIMEOUT), 0u); /* 已熄屏 */
}

MT_TEST(test_power_set_screen_on_syncs_state)
{
    power_state_t st;
    power_state_init(&st, T0, TIMEOUT);

    /* 状态未变化 → 不重复操作硬件 */
    CHECK_FALSE(power_set_screen_on(&st, true, T0 + 5u));

    CHECK(power_set_screen_on(&st, false, T0 + 100u));
    CHECK_FALSE(power_state_is_on(&st));
    CHECK_FALSE(power_set_screen_on(&st, false, T0 + 200u));

    /* 重新点亮会重置活跃时间 */
    CHECK(power_set_screen_on(&st, true, T0 + 300u));
    CHECK_EQ(st.last_activity_ms, T0 + 300u);
    CHECK_EQ(power_idle_remaining_ms(&st, T0 + 300u), TIMEOUT);
}

/* millis() 约 49.7 天回绕一次，倒计时不能被打断 */
MT_TEST(test_power_survives_millis_wraparound)
{
    power_state_t st;
    const uint32_t near_max = 0xFFFFFFFFu - 1000u;
    power_state_init(&st, near_max, TIMEOUT);

    /* 跨过 0 之后仍未超时 */
    CHECK_FALSE(power_tick(&st, near_max + 1500u));
    CHECK(power_state_is_on(&st));

    /* 累计超过 TIMEOUT 后熄屏 */
    CHECK(power_tick(&st, near_max + TIMEOUT));
    CHECK_FALSE(power_state_is_on(&st));
}

MT_TEST(test_power_timeout_zero_sleeps_immediately)
{
    power_state_t st;
    power_state_init(&st, T0, 0u);

    CHECK(power_tick(&st, T0));
    CHECK_FALSE(power_state_is_on(&st));
}

/* 空指针必须安全（供硬件层误调用时不崩） */
MT_TEST(test_power_null_safety)
{
    power_state_t st;
    power_state_init(&st, T0, TIMEOUT);

    power_state_init(NULL, T0, TIMEOUT);
    CHECK_FALSE(power_tick(NULL, T0));
    CHECK_FALSE(power_notify_touch(NULL, T0));
    CHECK_FALSE(power_set_screen_on(NULL, true, T0));
    CHECK_FALSE(power_state_is_on(NULL));
    CHECK_EQ(power_idle_remaining_ms(NULL, T0), 0u);
}

/* 生产配置：30 秒息屏，与 hal/display.cpp 使用同一常量 */
MT_TEST(test_power_default_timeout_config)
{
    CHECK_EQ(APP_SCREEN_IDLE_TIMEOUT_MS, 30u * 1000u);

    power_state_t st;
    power_state_init(&st, 0u, APP_SCREEN_IDLE_TIMEOUT_MS);
    CHECK_FALSE(power_tick(&st, APP_SCREEN_IDLE_TIMEOUT_MS - 1u));
    CHECK(power_tick(&st, APP_SCREEN_IDLE_TIMEOUT_MS));
}

MT_TEST(test_power_loop_delay_policy)
{
    /* 亮屏：夹紧在 [active_min, active_max] */
    CHECK_EQ(power_loop_delay_ms(true, 0u, 5u, 30u, 50u), 5u);
    CHECK_EQ(power_loop_delay_ms(true, 16u, 5u, 30u, 50u), 16u);
    CHECK_EQ(power_loop_delay_ms(true, 1000u, 5u, 30u, 50u), 30u);

    /* 息屏：无视 LVGL 建议，固定走低频休眠间隔 */
    CHECK_EQ(power_loop_delay_ms(false, 0u, 5u, 30u, 50u), 50u);
    CHECK_EQ(power_loop_delay_ms(false, 1000u, 5u, 30u, 50u), 50u);
}

MT_TEST(test_power_target_cpu_mhz_policy)
{
    CHECK_EQ(power_target_cpu_mhz(true, APP_CPU_FREQ_ACTIVE_MHZ, APP_CPU_FREQ_SLEEP_MHZ),
             APP_CPU_FREQ_ACTIVE_MHZ);
    CHECK_EQ(power_target_cpu_mhz(false, APP_CPU_FREQ_ACTIVE_MHZ, APP_CPU_FREQ_SLEEP_MHZ),
             APP_CPU_FREQ_SLEEP_MHZ);
}

MT_TEST(test_power_touch_should_poll_policy)
{
    /* 有 INT 中断或正在按压拖动：无论亮屏息屏都立即轮询 */
    CHECK(power_touch_should_poll(true, false, true, 100u, 100u, 150u, 250u));
    CHECK(power_touch_should_poll(false, false, true, 100u, 100u, 150u, 250u));
    CHECK(power_touch_should_poll(true, true, false, 100u, 100u, 150u, 250u));

    /* 亮屏无中断且未按压：仅超过 active_fallback_ms 才兜底轮询 */
    CHECK_FALSE(power_touch_should_poll(true, false, false, 249u, 100u, 150u, 250u));
    CHECK(power_touch_should_poll(true, false, false, 250u, 100u, 150u, 250u));

    /* 息屏无中断且未按压：按更慢的 sleep_fallback_ms 兜底轮询 */
    CHECK_FALSE(power_touch_should_poll(false, false, false, 349u, 100u, 150u, 250u));
    CHECK(power_touch_should_poll(false, false, false, 350u, 100u, 150u, 250u));

    /* millis() 32 位回绕安全 */
    const uint32_t last = 0xFFFFFF9Cu; /* MAX - 99 */
    CHECK_FALSE(power_touch_should_poll(true, false, false, last + 149u, last, 150u, 250u));
    CHECK(power_touch_should_poll(true, false, false, last + 150u, last, 150u, 250u));
}
