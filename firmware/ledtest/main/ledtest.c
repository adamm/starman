/*
   LED driver chain diagnostic for a newly assembled star.

   The nine LED1642GWs are chained: ESP MOSI -> U2 -> U3 -> ... -> U10 -> ESP MISO.
   CLK and LE are shared by all nine.  PWCLK, without which a driver's outputs never
   turn on, comes from a separate oscillator for each group of three:
   X1: U2-U4, X2: U5-U7, X3: U8-U10.

   Each cycle first prints electrical checks to the serial port, including the drivers'
   own test for open and shorted LEDs, then steps through:
     1-9. one driver at a time, written once and then left alone
     10.  everything, written once and then left alone
     11.  everything, rewritten continuously
     12.  one LED at a time

   If MOSI, SCLK or LE is shorted, it says so over serial, releases the lines, and stops.

   Press Play to move to the next step and stay there.  Hold it for a second to
   resume cycling.
*/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <driver/gpio.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "config.h"
#include "led1642gw.h"

#define ICS      9
#define CHANNELS 16
#define LEDS     (ICS * CHANNELS)

// 16-bit PWM duty.  The driver's gain is left at the game's default (about 7 mA).
#define LEVEL_AREA 0x4000
#define LEVEL_ONE  0x8000

#define TICK_MS       10
#define REGION_MS   3000
#define ALL_MS      8000
#define REFRESH_MS    30
#define WALK_MS      300
#define LONG_PRESS_MS 1000

// Commands are the number of clocks that LE is high for
#define KEY_WRITE_CONFIG  7
#define KEY_READ_CONFIG   8
#define KEY_DETECT_OPEN   9
#define KEY_DETECT_SHORT 10
#define KEY_DETECT_END   12

// Short detection trips when an output sits above a threshold.  The lowest, 1.8 V, is
// below where a good output sits with the LEDs on 5 V, so use the highest (3.5 V).
#define CONFIG_SHORT_3V5 (3 << 8)
#define DETECT_PASSES 5

#define STEP_STATIC  ICS         // The steps before this one are U2 to U10
#define STEP_REFRESH (ICS + 1)
#define STEP_WALK    (ICS + 2)
#define STEPS        (ICS + 3)

// Where each driver's LEDs are, looking at the lit side of the star
static const char *const region[ICS] = {
    "middle, between the eyes", // U2
    "top point",                // U3
    "right arm",                // U4
    "lower right body",         // U5
    "bottom right foot",        // U6
    "bottom middle",            // U7
    "bottom left foot",         // U8
    "lower left body",          // U9
    "left arm",                 // U10
};

// Schematic reference (D number) of each driver's OUT0 to OUT15, from U2 to U10
static const uint8_t led_ref[ICS][CHANNELS] = {
    { 40,  53,  64,  54,  41,  27,  26,  25,  24,  23,  22,  51,  38,  63,  52,  39},
    {  4,   1,   3,   7,  11,  12,  13,   8,   9,  14,  15,  16,  10,   6,   2,   5},
    { 49,  60,  50,  37,  36,  19,  20,  21,  17,  18,  35,  34,  33,  47,  59,  48},
    { 70,  69,  79,  80,  93,  92,  91,  81,  82,  83,  84,  73,  72,  71,  61,  62},
    {118, 104, 103, 117, 139, 129, 130, 131, 132, 133, 120, 141, 140, 106, 105, 119},
    { 96,  95,  94, 108, 107, 121, 122, 109, 110, 123, 124, 112, 111,  99,  98,  97},
    {126, 114, 113, 115, 116, 125, 134, 135, 136, 137, 138, 144, 143, 142, 128, 127},
    { 76,  65,  66,  75,  74,  85,  86,  87,  88, 102, 101, 100,  89,  90,  78,  77},
    { 57,  68,  58,  46,  45,  44,  31,  32,  28,  29,  30,  43,  42,  55,  67,  56},
};

static uint16_t frame[LEDS];
static int half_period_us = 0;
// Samples to skip before the first bit of a register read; measured by check_config()
static int read_offset = 1;


// The driver's buffer starts with U10's OUT15 and ends with U2's OUT0.  u is 0 for U2.
static int buffer_index(int u, int out)
{
    return (ICS - 1 - u) * CHANNELS + (CHANNELS - 1 - out);
}


static void show_frame(void)
{
    led1642gw_set_buffer(frame, LEDS);
    led1642gw_flush_buffer();
}


// Resend the settings too, in case a driver missed or lost them
static void setup_drivers(void)
{
    led1642gw_set_gain(DISPLAY_LIGHTS_DEFAULT_GAIN);
    led1642gw_flush_config();
    led1642gw_activate();
}


// Clock one bit in, and return what the end of the chain then shows
static int shift_bit(int bit)
{
    gpio_set_level(LIGHTS_MOSI_GPIO, bit);
    if (half_period_us) esp_rom_delay_us(half_period_us);
    gpio_set_level(LIGHTS_SCLK_GPIO, 1);
    if (half_period_us) esp_rom_delay_us(half_period_us);
    gpio_set_level(LIGHTS_SCLK_GPIO, 0);
    if (half_period_us) esp_rom_delay_us(half_period_us);
    return gpio_get_level(LIGHTS_MISO_GPIO);
}


// Send 16 bits, with LE high for the last le_clocks of them
static void shift_word(uint16_t data, int le_clocks)
{
    for (int i = 0; i < 16; i++) {
        if (i == 16 - le_clocks) gpio_set_level(LIGHTS_LE_GPIO, 1);
        shift_bit((data >> (15 - i)) & 1);
    }
    gpio_set_level(LIGHTS_LE_GPIO, 0);
}


// Stop here for good if any of the control lines is shorted, as driving shorted lines
// against each other strains the ESP's outputs.  Only one line is driven at a time,
// while the others listen, so that looking for a short doesn't cause that either.
static void stop_if_shorted(void)
{
    const int pin[3] = {LIGHTS_MOSI_GPIO, LIGHTS_SCLK_GPIO, LIGHTS_LE_GPIO};
    const char *const name[3] = {"MOSI", "SCLK", "LE"};
    const gpio_config_t released = {
        .pin_bit_mask = (1ULL << LIGHTS_MOSI_GPIO) | (1ULL << LIGHTS_SCLK_GPIO) |
                        (1ULL << LIGHTS_LE_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
    };
    bool ok = true;

    ESP_ERROR_CHECK(gpio_config(&released));
    esp_rom_delay_us(100);
    for (int i = 0; i < 3; i++) {
        if (gpio_get_level(pin[i])) {
            printf("  FAIL: %s is high with nothing driving it: shorted to power?\n", name[i]);
            ok = false;
        }
    }

    // A line stuck high would make every other result misleading
    const bool stuck = !ok;
    for (int high = 0; !stuck && high < 3; high++) {
        gpio_set_level(pin[high], 1);
        gpio_set_direction(pin[high], GPIO_MODE_INPUT_OUTPUT);
        esp_rom_delay_us(20);
        int level[3];
        for (int i = 0; i < 3; i++) level[i] = gpio_get_level(pin[i]);
        gpio_set_direction(pin[high], GPIO_MODE_INPUT);
        gpio_set_level(pin[high], 0);
        esp_rom_delay_us(100);

        if (!level[high]) {
            printf("  FAIL: %s stays low when driven high: shorted to ground?\n", name[high]);
            ok = false;
        }
        for (int i = 0; i < 3; i++) {
            // The same short shows again when driving its other end
            if (i > high && level[i]) {
                printf("  FAIL: %s is shorted to %s\n", name[high], name[i]);
                ok = false;
            }
        }
    }

    if (!ok) {
        printf("Stopped, with the lines released.  Unplug, fix the short, and try again.\n");
        for (;;) vTaskDelay(portMAX_DELAY);
    }

    for (int i = 0; i < 3; i++) {
        gpio_set_pull_mode(pin[i], GPIO_FLOATING);
        gpio_set_direction(pin[i], GPIO_MODE_OUTPUT);
    }
}


// Does anything drive MISO, and does it follow the data?
static bool check_miso(void)
{
    int level[2];

    for (int bit = 0; bit < 2; bit++) {
        for (int i = 0; i < LEDS + 16; i++) shift_bit(bit);
        // Pull the opposite way: a driven line ignores this, a floating one follows it
        gpio_set_pull_mode(LIGHTS_MISO_GPIO, bit ? GPIO_PULLDOWN_ONLY : GPIO_PULLUP_ONLY);
        esp_rom_delay_us(100);
        level[bit] = gpio_get_level(LIGHTS_MISO_GPIO);
        gpio_set_pull_mode(LIGHTS_MISO_GPIO, GPIO_FLOATING);
    }

    if (level[0] == 0 && level[1] == 1) return true;
    if (level[0] == 1 && level[1] == 0)
        printf("  FAIL: MISO is floating: U10 SDO (pin 22) isn't connected to the ESP\n");
    else
        printf("  FAIL: MISO is stuck %s: the chain is broken somewhere, or MISO is shorted\n",
               level[0] ? "high" : "low");
    return false;
}


// Shift pseudo-random bits through the chain, without latching them, and measure how
// many clocks later they come out of the far end.
static void check_chain(int delay_us)
{
    #define SENT   640
    #define WINDOW 320
    static uint8_t in[SENT], out[SENT];
    uint16_t lfsr = 0xACE1;
    int best = 0, best_errors = SENT;

    half_period_us = delay_us;
    for (int i = 0; i < SENT; i++) {
        lfsr = (lfsr >> 1) ^ (-(lfsr & 1) & 0xB400);
        in[i] = lfsr & 1;
        out[i] = shift_bit(in[i]);
    }
    half_period_us = 0;

    for (int d = 0; d < SENT - WINDOW; d++) {
        int errors = 0;
        for (int i = WINDOW; i < SENT; i++) errors += out[i] != in[i - d];
        if (errors < best_errors) {
            best_errors = errors;
            best = d;
        }
    }

    const char *speed = delay_us ? "slow" : "full speed";
    int bits = best + 1;

    if (best_errors == 0 && bits == LEDS)
        printf("  ok: data passes through all %d drivers (%s)\n", ICS, speed);
    else if (best_errors == 0)
        printf("  FAIL: the chain is %d bits long instead of %d (%s): %d drivers' worth\n",
               bits, LEDS, speed, bits / CHANNELS);
    else if (best_errors < (SENT - WINDOW) / 4)
        printf("  FAIL: %d of %d bits corrupted after %d clocks (%s): bad CLK or data signal\n",
               best_errors, SENT - WINDOW, bits, speed);
    else
        printf("  FAIL: what comes out doesn't resemble what went in (%s)\n", speed);
}


// Collect what the drivers shift out after a read command: got[0] is what's there
// before any clock
static void read_chain(uint8_t got[LEDS + 1])
{
    got[0] = gpio_get_level(LIGHTS_MISO_GPIO);
    for (int i = 1; i <= LEDS; i++) got[i] = shift_bit(0);
}


// The word for driver u (0 is U2).  U10's comes out first, most significant bit first.
static uint16_t chain_word(const uint8_t got[LEDS + 1], int offset, int u)
{
    uint16_t word = 0;

    for (int b = 0; b < 16; b++) word = (word << 1) | got[offset + (ICS - 1 - u) * 16 + b];
    return word;
}


// Give each driver a different gain, then read them all back.  This shows whether each
// driver acts on commands, which takes both CLK and LE.
static bool check_config(void)
{
    uint8_t got[LEDS + 1];
    int matches[2] = {0, 0};
    bool ok = true;

    for (int u = ICS - 1; u >= 0; u--) {       // U10's word goes first
        shift_word(20 + u, u == 0 ? KEY_WRITE_CONFIG : 0);
    }
    shift_word(0, KEY_READ_CONFIG);
    read_chain(got);

    // The datasheet has the first bit appear after one clock; accept either alignment
    for (int offset = 0; offset < 2; offset++) {
        for (int u = 0; u < ICS; u++) matches[offset] += chain_word(got, offset, u) == 20 + u;
    }
    read_offset = matches[1] >= matches[0] ? 1 : 0;

    for (int u = 0; u < ICS; u++) {
        uint16_t value = chain_word(got, read_offset, u);
        printf("  %s U%-2d config reads 0x%04x, expected 0x%04x\n",
               value == 20 + u ? "ok:  " : "FAIL:", u + 2, value, 20 + u);
        ok = ok && value == 20 + u;
    }
    return ok;
}


// Have the drivers test their own LEDs.  failed[u] gets a bit set for each bad output.
static void detect(int key, uint16_t failed[ICS])
{
    uint8_t got[LEDS + 1];

    for (int u = ICS - 1; u >= 0; u--) {
        shift_word(DISPLAY_LIGHTS_DEFAULT_GAIN | CONFIG_SHORT_3V5,
                   u == 0 ? KEY_WRITE_CONFIG : 0);
    }
    led1642gw_activate();
    // Only lit outputs can be tested.  Half duty keeps them turning on and off.
    for (int i = 0; i < LEDS; i++) frame[i] = 0x8000;
    show_frame();
    vTaskDelay(pdMS_TO_TICKS(20));

    shift_word(0, key);
    vTaskDelay(pdMS_TO_TICKS(20));
    shift_word(0, KEY_DETECT_END);
    read_chain(got);

    for (int u = 0; u < ICS; u++) {
        failed[u] = ~chain_word(got, read_offset, u); // A 0 from the driver is a fault
    }
}


static void check_leds(void)
{
    const int key[2] = {KEY_DETECT_OPEN, KEY_DETECT_SHORT};
    const char *const name[2] = {"open", "shorted"};
    static uint8_t count[2][ICS][CHANNELS];
    bool ok = true;

    memset(count, 0, sizeof(count));
    for (int pass = 0; pass < DETECT_PASSES; pass++) {
        for (int mode = 0; mode < 2; mode++) {
            uint16_t failed[ICS];
            detect(key[mode], failed);
            for (int u = 0; u < ICS; u++) {
                for (int out = 0; out < CHANNELS; out++) count[mode][u][out] += (failed[u] >> out) & 1;
            }
        }
    }

    for (int mode = 0; mode < 2; mode++) {
        for (int u = 0; u < ICS; u++) {
            int all = 0;
            for (int out = 0; out < CHANNELS; out++) all += count[mode][u][out] == DETECT_PASSES;
            if (all == CHANNELS) {
                printf("  FAIL: U%d reports every output %s: suspect its clock or the test, not the LEDs\n",
                       u + 2, name[mode]);
                ok = false;
                continue;
            }
            for (int out = 0; out < CHANNELS; out++) {
                if (count[mode][u][out] == 0) continue;
                // OUT0 to OUT15 are pins 5 to 20
                printf("  FAIL: D%d (U%d OUT%d, pin %d) %s in %d of %d passes\n",
                       led_ref[u][out], u + 2, out, out + 5, name[mode],
                       count[mode][u][out], DETECT_PASSES);
                ok = false;
            }
        }
    }
    if (ok) printf("  ok: no driver reports an open or shorted LED\n");
}


static void report(void)
{
    printf("\n===== Electrical checks =====\n");
    stop_if_shorted();
    printf("  ok: MOSI, SCLK and LE aren't shorted to ground or each other\n");
    if (check_miso()) {
        check_chain(0);
        check_chain(5);
        // Reading the LED results relies on the drivers taking commands
        if (check_config()) check_leds();
    }
    printf("PWCLK can't be checked from here: expect 30 MHz on pin 21 of every driver.\n\n");
}


static void enter_step(int step)
{
    if (step == 0) report();

    setup_drivers();
    memset(frame, 0, sizeof(frame));

    if (step < ICS) {
        for (int out = 0; out < CHANNELS; out++) frame[buffer_index(step, out)] = LEVEL_AREA;
        printf("Step %d: U%d only, %s (clock X%d)\n",
               step + 1, step + 2, region[step], step / 3 + 1);
    }
    else if (step == STEP_STATIC || step == STEP_REFRESH) {
        for (int i = 0; i < LEDS; i++) frame[i] = LEVEL_AREA;
        printf("Step %d: all LEDs, %s\n", step + 1,
               step == STEP_STATIC ? "written once (nothing on the bus now)" : "rewritten continuously");
    }
    else {
        printf("Step %d: one LED at a time\n", step + 1);
    }

    show_frame();
}


static void walk(int n)
{
    int u = n / CHANNELS, out = n % CHANNELS;

    memset(frame, 0, sizeof(frame));
    frame[buffer_index(u, out)] = LEVEL_ONE;
    show_frame();
    printf("  U%d OUT%d -> D%d\n", u + 2, out, led_ref[u][out]);
}


void app_main(void)
{
    // Keep the amplifier muted (active low)
    gpio_set_direction(MUSIC_AMP_MUTE_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(MUSIC_AMP_MUTE_GPIO, 0);

    gpio_set_direction(PLAY_GAME_GPIO, GPIO_MODE_INPUT);
    gpio_set_pull_mode(PLAY_GAME_GPIO, GPIO_PULLUP_ONLY);

    stop_if_shorted(); // Before the driver starts using the lines
    led1642gw_init();

    bool manual = false, was_pressed = false, long_done = false;
    int step = 0, elapsed = 0, held = 0, led = 0;

    enter_step(step);

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
        elapsed += TICK_MS;

        if (step == STEP_REFRESH && elapsed % REFRESH_MS == 0) show_frame();
        if (step == STEP_WALK && elapsed % WALK_MS == 0) {
            walk(led);
            led = (led + 1) % LEDS;
        }

        bool next = false;
        bool pressed = gpio_get_level(PLAY_GAME_GPIO) == 0;

        if (pressed) {
            held += TICK_MS;
            if (held >= LONG_PRESS_MS && !long_done) {
                long_done = true;
                manual = false;
                elapsed = 0;
                printf("Cycling automatically\n");
            }
        }
        else if (was_pressed) {
            // Act on release; ignore contact bounce
            if (held >= 3 * TICK_MS && !long_done) {
                manual = true;
                next = true;
            }
            held = 0;
            long_done = false;
        }
        was_pressed = pressed;

        int duration = step < ICS ? REGION_MS : step == STEP_WALK ? LEDS * WALK_MS : ALL_MS;
        // In the walk, finish every LED before moving on
        if (!manual && (step == STEP_WALK ? elapsed > duration : elapsed >= duration)) next = true;

        if (next) {
            step = (step + 1) % STEPS;
            elapsed = 0;
            led = 0;
            enter_step(step);
        }
    }
}
