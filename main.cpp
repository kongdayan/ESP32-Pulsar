#include <Arduino.h>

#include <lvgl.h>

#include "app_config.h"
#include "ble_usage.h"
#include "display.h"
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
  uint32_t wait_ms = lv_timer_handler();
  display_power_tick();

  if (wait_ms < APP_MAIN_LOOP_DELAY_MS) {
    wait_ms = APP_MAIN_LOOP_DELAY_MS;
  } else if (wait_ms > APP_MAIN_LOOP_MAX_DELAY_MS) {
    wait_ms = APP_MAIN_LOOP_MAX_DELAY_MS;
  }
  vTaskDelay(wait_ms);
}
