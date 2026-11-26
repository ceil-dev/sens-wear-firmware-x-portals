// Copyright (c) 2026 ceil.dev
// SPDX-License-Identifier: MIT

// The XIAO stand-in's own properties: the object "board", the last row of the env senswear
// (src/bluetooth/services/portals). They are the XIAO's LED and button, the chip's temperature
// sensor, the accelerometer of a XIAO Sense, and the board itself. The rows' functions run in the
// portals thread and wait only for the hardware; the longest is the first read of motion, as the
// driver's start of the accelerometer waits 35 ms. What they share with the system work queue and
// the button's timer is plain values.
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/reboot.h>

#include "portals.h"
#include "portals_lbs.h"

#define XIAO_BUTTON_SAMPLE_MS 20 // how often the button is read
#define XIAO_MOTION_KEPT_MS 20	 // how long one sample of the accelerometer serves the reads
#define XIAO_RESTART_DELAY_MS 500

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(board_led), gpios);
static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), button_gpios);
static const struct device* const temp_sensor = DEVICE_DT_GET(DT_NODELABEL(temp));
static const struct device* const accelerometer = DEVICE_DT_GET(DT_NODELABEL(lsm6ds3tr_c));

// ───────────────────────────────── the LED ───────────────────────────────────
// The pin is set here only: by led, and by each step of a blink.

static bool led_on;
static int32_t blink_period_ms = 300;
static int32_t blink_steps; // the half-steps of the blink still to come

static bool read_led(void) {
	return led_on;
}

// led_on goes first: a step of a blink that runs in between sets the pin from it.
static bool write_led(bool on) {
	led_on = on;
	return gpio_pin_set_dt(&led, on) == 0;
}

// From 50 to 2000 ms: another is refused.
static bool check_blink_period(int32_t ms) {
	return ms >= 50 && ms <= 2000;
}

// One half-step, on the system work queue. With an even count left it shows the opposite of led_on
// and with an odd one led_on, so the last step leaves the LED as led says.
static void blink_step(struct k_work* work) {
	if (blink_steps <= 0) {
		return;
	}
	(void) gpio_pin_set_dt(&led, blink_steps % 2 == 0 ? !led_on : led_on);
	if (--blink_steps > 0) {
		(void) k_work_schedule(k_work_delayable_from_work(work), K_MSEC(blink_period_ms / 2));
	}
}

static K_WORK_DELAYABLE_DEFINE(blink_work, blink_step);

// Takes how many times, from 1 to 20, and returns at once. A call during a blink starts it over:
// the system work queue's thread is cooperative, so no step runs between the cancel and the new
// count.
static persistence_value blink(const persistence_value* takes) {
	if (takes->number < 1 || takes->number > 20) {
		return persistence_error(.reason = "it takes a number from 1 to 20");
	}
	(void) k_work_cancel_delayable(&blink_work);
	blink_steps = 2 * takes->number;
	if (k_work_schedule(&blink_work, K_NO_WAIT) < 0) {
		return persistence_error(.reason = "the blink did not start");
	}
	return persistence_nothing;
}

// ───────────────────────────────── the button ────────────────────────────────

static bool button_held;
static int32_t button_presses; // since start

// In the timer's interrupt. The button is held, or released, when two readings in a row say so,
// and a press counts when it becomes held. The pin is only read: MPU_IRQ# shares it, and the
// BHI360 driver may take its interrupt.
static void sample_button(struct k_timer* timer) {
	static bool before; // the reading before this one
	bool now = gpio_pin_get_dt(&button) > 0;
	ARG_UNUSED(timer);
	if (now == before && now != button_held) {
		button_held = now;
		if (now) {
			button_presses++;
		}
	}
	before = now;
}

static K_TIMER_DEFINE(button_timer, sample_button, NULL);

// ───────────────────────────────── the chip ──────────────────────────────────

// Whole degrees, from the chip's own sensor. A read that fails gives 0.
static int32_t read_temperature(void) {
	struct sensor_value value;
	if (sensor_sample_fetch(temp_sensor) < 0 ||
		sensor_channel_get(temp_sensor, SENSOR_CHAN_DIE_TEMP, &value) < 0) {
		return 0;
	}
	return value.val1;
}

static int32_t read_uptime(void) {
	return (int32_t) k_uptime_seconds();
}

// The rows' functions run in the portals thread, so this is its stack.
static int32_t read_stack_free(void) {
	size_t unused;
	if (k_thread_stack_space_get(k_current_get(), &unused) < 0) {
		return 0;
	}
	return (int32_t) unused;
}

static void restart_now(struct k_work* work) {
	ARG_UNUSED(work);
	sys_reboot(SYS_REBOOT_COLD);
}

static K_WORK_DELAYABLE_DEFINE(restart_work, restart_now);

// Half a second later, so that the answer leaves first.
static persistence_value restart(const persistence_value* takes) {
	ARG_UNUSED(takes);
	if (k_work_schedule(&restart_work, K_MSEC(XIAO_RESTART_DELAY_MS)) < 0) {
		return persistence_error(.reason = "the restart was not scheduled");
	}
	return persistence_nothing;
}

// ───────────────────────────────── the accelerometer ─────────────────────────

// x, y or z in mg. The first read starts the accelerometer, long after the hog on P0.01 gave it
// power, and a sample serves the reads of XIAO_MOTION_KEPT_MS, so that x, y and z of one read come
// from one fetch. device_init() answers -EALREADY after its first time, a failed start included,
// which device_is_ready() tells apart. A device that did not start, or a failed fetch, reads 0;
// the driver answers a fetch of the three 0 even when the bus read fails, keeping its last sample.
static int32_t read_motion(size_t axis) {
	static struct sensor_value sample[3];
	static int64_t sampled_ms = -XIAO_MOTION_KEPT_MS;
	if (k_uptime_get() - sampled_ms >= XIAO_MOTION_KEPT_MS) {
		(void) device_init(accelerometer);
		if (!device_is_ready(accelerometer) ||
			sensor_sample_fetch_chan(accelerometer, SENSOR_CHAN_ACCEL_XYZ) < 0 ||
			sensor_channel_get(accelerometer, SENSOR_CHAN_ACCEL_XYZ, sample) < 0) {
			memset(sample, 0, sizeof(sample));
		}
		sampled_ms = k_uptime_get();
	}
	return sensor_ms2_to_mg(&sample[axis]);
}

static int32_t read_motion_x(void) {
	return read_motion(0);
}

static int32_t read_motion_y(void) {
	return read_motion(1);
}

static int32_t read_motion_z(void) {
	return read_motion(2);
}

// ───────────────────────────────── the object ────────────────────────────────

const persistence_row portals_lbs_board = {
	.object =
		{.type = PERSISTENCE_TYPE_OBJECT,
		 .key = "board",
		 .description = "the XIAO board itself",
		 PERSISTENCE_ROWS(PERSISTENCE_BOOLEAN(.key = "led",
											  .description = "its LED, on or off",
											  .writable = true,
											  .get = read_led,
											  .set = write_led),
						  PERSISTENCE_FUNCTION(
								  .key = "blink",
								  .description = "blinks the LED that many times",
								  .call = blink,
								  .input = PERSISTENCE_NUMBER(.description =
																  "how many times, from 1 to 20")),
						  PERSISTENCE_NUMBER(.key = "blink_period",
											 .unit = "ms",
											 .description =
												 "how long one blink takes, from 50 to 2000",
											 .at = &blink_period_ms,
											 .writable = true,
											 .set = check_blink_period),
						  PERSISTENCE_BOOLEAN(.key = "button",
											  .description = "whether its button is held",
											  .at = &button_held),
						  PERSISTENCE_NUMBER(.key = "presses",
											 .unit = "count",
											 .description = "how many times the button was pressed",
											 .at = &button_presses),
						  PERSISTENCE_NUMBER(.key = "temperature",
											 .unit = "celsius",
											 .description = "the chip's temperature",
											 .get = read_temperature),
						  PERSISTENCE_NUMBER(.key = "uptime",
											 .unit = "seconds",
											 .description = "how long it has been on",
											 .get = read_uptime),
						  PERSISTENCE_OBJECT(
								  .key = "motion",
								  .description = "the accelerometer of a XIAO Sense",
								  PERSISTENCE_ROWS(PERSISTENCE_NUMBER(.key = "x",
																	  .unit = "mg",
																	  .get = read_motion_x),
												   PERSISTENCE_NUMBER(.key = "y",
																	  .unit = "mg",
																	  .get = read_motion_y),
												   PERSISTENCE_NUMBER(.key = "z",
																	  .unit = "mg",
																	  .get = read_motion_z))),
						  PERSISTENCE_NUMBER(.key = "stack_free",
											 .unit = "bytes",
											 .description =
												 "the least stack the portals thread had free",
											 .get = read_stack_free),
						  PERSISTENCE_FUNCTION(.key = "restart",
											   .description =
												   "restarts the board half a second later",
											   .call = restart))},
};

// ───────────────────────────────── at start ──────────────────────────────────

// The LED, off, and the button, read from then on.
static int xiao_portals_init(void) {
	int ret = gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
	if (ret < 0) {
		return ret;
	}
	ret = gpio_pin_configure_dt(&button, GPIO_INPUT);
	if (ret < 0) {
		return ret;
	}
	k_timer_start(&button_timer, K_MSEC(XIAO_BUTTON_SAMPLE_MS), K_MSEC(XIAO_BUTTON_SAMPLE_MS));
	return 0;
}

SYS_INIT(xiao_portals_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
