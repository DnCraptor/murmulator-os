/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2019 Ha Thach (tinyusb.org)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "tusb.h"
#include "bsp/board_api.h"
#include "usb.h"
#include "FreeRTOS.h"
#include "task.h"
#include "cmd.h"

//--------------------------------------------------------------------+
// MACRO CONSTANT TYPEDEF PROTYPES
//--------------------------------------------------------------------+

/* Blink pattern
 * - 250 ms  : device not mounted
 * - 1000 ms : device mounted
 * - 2500 ms : device is suspended
 */
enum  {
  BLINK_NOT_MOUNTED = 250,
  BLINK_MOUNTED = 1000,
  BLINK_SUSPENDED = 2500,
};

static uint32_t blink_interval_ms = BLINK_NOT_MOUNTED;

void led_blinking_task(void);
void cdc_task(void);

static usb_detached_handler_t usb_detached_handler = NULL;

static bool usb_stack_initialized = false;
static volatile bool usb_task_active = false;

bool set_usb_detached_handler(usb_detached_handler_t h) {
    if (h && usb_detached_handler) return false;
    usb_detached_handler = h; // NULL - the application, that owns the handler, is going to be unloaded
    return true;
}

static void pico_usb_drive_finish_eject(void) {
    // The host should receive the status of the "eject" command before the device is disconnected
    uint32_t start_ms = board_millis();
    while (board_millis() - start_ms < 250) {
        tud_task();
        cdc_task();
        vTaskDelay(1);
    }
    // Next tud_connect() causes a new enumeration by the host
    tud_disconnect();
    start_ms = board_millis();
    while (board_millis() - start_ms < 20) {
        tud_task();
        vTaskDelay(1);
    }
    board_led_write(false);
    blink_interval_ms = BLINK_NOT_MOUNTED;
}

static void usb_task(void *pv) {
    (void)pv;
    while (!tud_msc_ejected()) {
        pico_usb_drive_heartbeat();
        vTaskDelay(1);
    }
    pico_usb_drive_finish_eject();
    usb_task_active = false;
    if (usb_detached_handler) {
        // the handler belongs to the foreground application, and it may use its context
        vTaskSetThreadLocalStoragePointer(NULL, 0, get_cmd_startup_ctx());
        usb_detached_handler();
    }
    vTaskDelete(NULL);
}

void usb_driver(bool on) {
  if (on) {
    if (usb_task_active) {
        if (!tud_msc_ejected()) return; // already turned on
        while (usb_task_active) vTaskDelay(1); // let previous session to be finished
    }
    init_pico_usb_drive();
    usb_task_active = true;
    // the handler of an application is called on this stack, so it is the same as for an application
    if (pdPASS != xTaskCreate(usb_task, "usb_task", 1024/*x 4 = 4096*/, NULL, configMAX_PRIORITIES - 1, NULL)) {
        usb_task_active = false;
        set_tud_msc_ejected(true);
        tud_disconnect();
    }
  } else {
    // TODO: lookup for the better way
    set_tud_msc_ejected(true);    
  }
}

/*------------- MAIN -------------*/
void init_pico_usb_drive() {
    set_tud_msc_ejected(false);
    if (usb_stack_initialized) { // tud_init() does nothing on the second call
        tud_connect();
        return;
    }
    board_init();
    // init device stack on configured roothub port
    tud_init(BOARD_TUD_RHPORT);
    if (board_init_after_tusb) {
       board_init_after_tusb();
    }
    usb_stack_initialized = true;
}

void pico_usb_drive_heartbeat() {
    if (tud_msc_ejected()) { // TODO: ???
        char buf[4] = { 0, 0, 0, 0 };
        tud_cdc_write(buf, 4);
        tud_cdc_write_flush();
        blink_interval_ms = BLINK_NOT_MOUNTED;
        tud_disconnect();
        return;
    }
    tud_task(); // tinyusb device task
    led_blinking_task();
    cdc_task();
}

void in_flash_drive() {
  init_pico_usb_drive();
  while(!tud_msc_ejected()) {
    pico_usb_drive_heartbeat();
    //if_swap_drives();
  }
  pico_usb_drive_finish_eject();
}

//--------------------------------------------------------------------+
// Device callbacks
//--------------------------------------------------------------------+
// Invoked when device is mounted
void tud_mount_cb(void) {
  blink_interval_ms = BLINK_MOUNTED;
}

// Invoked when device is unmounted
void tud_umount_cb(void) {
  blink_interval_ms = BLINK_NOT_MOUNTED;
}

// Invoked when usb bus is suspended
// remote_wakeup_en : if host allow us  to perform remote wakeup
// Within 7ms, device must draw an average of current less than 2.5 mA from bus
void tud_suspend_cb(bool remote_wakeup_en) {
  (void) remote_wakeup_en;
  blink_interval_ms = BLINK_SUSPENDED;
}

// Invoked when usb bus is resumed
void tud_resume_cb(void) {
  blink_interval_ms = tud_mounted() ? BLINK_MOUNTED : BLINK_NOT_MOUNTED;
}

// Invoked to determine max LUN
uint8_t tud_msc_get_maxlun_cb(void) {
  return 1;
}

//--------------------------------------------------------------------+
// USB CDC
//--------------------------------------------------------------------+
void cdc_task(void)
{
  // connected() check for DTR bit
  // Most but not all terminal client set this when making connection
  // if ( tud_cdc_connected() )
  {
    // connected and there are data available
    if ( tud_cdc_available() )
    {
      // read data
      char buf[64];
      uint32_t count = tud_cdc_read(buf, sizeof(buf));
      (void) count;

      // Echo back
      // Note: Skip echo by commenting out write() and write_flush()
      // for throughput test e.g
      //    $ dd if=/dev/zero of=/dev/ttyACM0 count=10000
      tud_cdc_write(buf, count);
      tud_cdc_write_flush();
    }
  }
}

// Invoked when cdc when line state changed e.g connected/disconnected
void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
  (void) itf;
  (void) rts;

  // TODO set some indicator
  if ( dtr )
  {
    // Terminal connected
  }else
  {
    // Terminal disconnected
  }
}

// Invoked when CDC interface received data from host
void tud_cdc_rx_cb(uint8_t itf)
{
  (void) itf;
}

//--------------------------------------------------------------------+
// BLINKING TASK
//--------------------------------------------------------------------+
void led_blinking_task(void)
{
  static uint32_t start_ms = 0;
  static bool led_state = false;

  // Blink every interval ms
  if ( board_millis() - start_ms < blink_interval_ms) return; // not enough time
  start_ms += blink_interval_ms;

  board_led_write(led_state);
  led_state = 1 - led_state; // toggle
}
