#include <Arduino.h>

#include <lvgl.h>

#include "app_config.h"
#include "ble_usage.h"
#include "display.h"
#include "power_mgmt.h"
#include "sd_card.h"
#include "ui.h"

void setup()
{
  delay(APP_BOOT_DELAY_MS);
  Serial.begin(APP_SERIAL_BAUD);
  display_init();
  sd_card_init();
  ble_usage_init();
  ui_init();
}

void loop()
{
  const uint32_t next_ms = lv_timer_handler();
  display_power_tick();
  vTaskDelay(power_loop_delay_ms(display_is_screen_on(), next_ms,
                                 APP_MAIN_LOOP_DELAY_MS, APP_MAIN_LOOP_MAX_DELAY_MS,
                                 APP_MAIN_LOOP_SLEEP_DELAY_MS));
}
