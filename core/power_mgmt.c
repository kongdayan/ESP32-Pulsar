#include "power_mgmt.h"

#include <stddef.h>

void power_state_init(power_state_t *state, uint32_t now_ms, uint32_t idle_timeout_ms)
{
    if (state == NULL) return;
    state->idle_timeout_ms  = idle_timeout_ms;
    state->last_activity_ms = now_ms;
    state->screen_on        = true;
}

bool power_state_is_on(const power_state_t *state)
{
    return (state != 0) && state->screen_on;
}

bool power_notify_touch(power_state_t *state, uint32_t now_ms)
{
    if (state == NULL) return false;

    state->last_activity_ms = now_ms;
    if (state->screen_on) return false;

    state->screen_on = true;
    return true;
}

bool power_tick(power_state_t *state, uint32_t now_ms)
{
    if (state == NULL || !state->screen_on) return false;

    /* uint32 相减天然处理 millis() 回绕 */
    if ((uint32_t)(now_ms - state->last_activity_ms) >= state->idle_timeout_ms) {
        state->screen_on = false;
        return true;
    }
    return false;
}

bool power_set_screen_on(power_state_t *state, bool on, uint32_t now_ms)
{
    if (state == NULL || state->screen_on == on) return false;

    state->screen_on = on;
    if (on) state->last_activity_ms = now_ms;
    return true;
}

uint32_t power_idle_remaining_ms(const power_state_t *state, uint32_t now_ms)
{
    if (state == NULL || !state->screen_on) return 0u;

    const uint32_t elapsed = (uint32_t)(now_ms - state->last_activity_ms);
    if (elapsed >= state->idle_timeout_ms) return 0u;
    return state->idle_timeout_ms - elapsed;
}

uint32_t power_loop_delay_ms(bool screen_on, uint32_t lv_next_ms,
                             uint32_t active_min_ms, uint32_t active_max_ms,
                             uint32_t sleep_ms)
{
    if (!screen_on) return sleep_ms;
    if (lv_next_ms < active_min_ms) return active_min_ms;
    if (lv_next_ms > active_max_ms) return active_max_ms;
    return lv_next_ms;
}

uint32_t power_target_cpu_mhz(bool screen_on, uint32_t active_mhz, uint32_t sleep_mhz)
{
    return screen_on ? active_mhz : sleep_mhz;
}

bool power_touch_should_poll(bool screen_on, bool was_pressed, bool irq_pending,
                             uint32_t now_ms, uint32_t last_poll_ms,
                             uint32_t active_fallback_ms, uint32_t sleep_fallback_ms)
{
    if (irq_pending || was_pressed) return true;

    const uint32_t fallback_ms = screen_on ? active_fallback_ms : sleep_fallback_ms;
    return (uint32_t)(now_ms - last_poll_ms) >= fallback_ms;
}
