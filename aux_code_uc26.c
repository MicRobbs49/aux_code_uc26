#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/clocks.h"
#include "hardware/pwm.h"
#include "hardware/adc.h"

#include "ws2812.pio.h" 

// ------------------- PIN / STRIP CONFIG -------------------
#define LEFT_REAR_LED_PIN   15
#define RIGHT_REAR_LED_PIN  14
#define REAR_LED_COUNT      25

#define LEFT_FRONT_LED_PIN  4
#define RIGHT_FRONT_LED_PIN 3
#define FRONT_LED_COUNT     40

//Brake Lights
#define BRAKE_SENSE_PIN 29
#define BRAKE_LED_PIN 13
#define BRAKE_ADC_CHANNEL 3
#define BRAKE_THRESHOLD 700
#define BRAKE_LED_COUNT 21

// SPDT switch:
#define LEFT_IND_SWITCH_PIN   5
#define RIGHT_IND_SWITCH_PIN  6

// Hazard button
#define HAZARD_SW_PIN         10

//Wiper stuff
#define WIPER_SW_PIN    12
#define WIPER_PIN       11
// Servo pulse widths
#define WIPER_LEFT_US    1000
#define WIPER_RIGHT_US   3000
#define WIPER_PARK_US    3000   // side to move to when turned off

#define WIPER_STEP_US    8      // smaller = smoother/slower
#define WIPER_STEP_MS    10     // bigger = slower

#define BLINK_MS 500


static inline uint32_t grb_u32(uint8_t r, uint8_t g, uint8_t b) {
    // WS2812 expects GRB order
    return ((uint32_t)g << 16) | ((uint32_t)r << 8) | (uint32_t)b;
}

static inline void put_pixel(PIO pio, int sm, uint32_t pixel_grb) {
    // ws2812.pio programs typically expect left-aligned data
    //pio_sm_put_blocking(pio, sm, pixel_grb << 8u);
    pio_sm_put_blocking(pio, sm, pixel_grb);
}

static void strip_fill(PIO pio, int sm, int n_leds, uint32_t color_grb) {
    for (int i = 0; i < n_leds; i++) {
        put_pixel(pio, sm, color_grb);
    }
}

static void ws2812_init(PIO pio, int sm, uint offset, uint pin) {
    pio_sm_config c = ws2812_program_get_default_config(offset);

    // Most ws2812 PIO programs use sideset for the data pin
    sm_config_set_sideset_pins(&c, pin);

    // Shift out MSB first, autopull every 24 bits (RGB)
    sm_config_set_out_shift(&c, false, true, 24);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);

    // WS2812 uses 800kHz, and the common ws2812.pio uses 10 cycles per bit
    const float freq = 800000.0f;
    const float cycles_per_bit = 10.0f;
    float div = (float)clock_get_hz(clk_sys) / (freq * cycles_per_bit);
    sm_config_set_clkdiv(&c, div);

    pio_gpio_init(pio, pin);
    pio_sm_set_consecutive_pindirs(pio, sm, pin, 1, true);

    pio_sm_init(pio, sm, offset, &c);
    pio_sm_set_enabled(pio, sm, true);
}

static void servo_init(uint pin) {
    gpio_set_function(pin, GPIO_FUNC_PWM);

    uint slice = pwm_gpio_to_slice_num(pin);

    // Set PWM frequency to 50 Hz
    // Pico clock = 125 MHz
    // Divider and wrap chosen to give 20ms period
    pwm_config config = pwm_get_default_config();
    pwm_config_set_clkdiv(&config, 64.0f);

    // Wrap value:
    // 125MHz / 64 = 1.953 MHz tick rate
    // 20ms period → 0.02 * 1.953e6 ≈ 39062
    pwm_config_set_wrap(&config, 39062);

    pwm_init(slice, &config, true);
}

static void servo_set_us(uint pin, uint16_t pulse_us) {
    uint slice = pwm_gpio_to_slice_num(pin);

    // Tick rate after divider = 1.953 MHz → 0.512 us per tick
    float ticks_per_us = 1.953f;

    uint16_t level = (uint16_t)(pulse_us * ticks_per_us);

    pwm_set_gpio_level(pin, level);
}

static inline bool wiper_on(void) {
    // Active-high (button shorts to 5V when pressed)
    return gpio_get(WIPER_SW_PIN);
}

typedef enum {
    SIG_NONE = 0,
    SIG_LEFT,
    SIG_RIGHT
} signal_t;

static signal_t read_signal(void) {
    // Active-low
    bool left_active  = (gpio_get(LEFT_IND_SWITCH_PIN)  == 0);
    bool right_active = (gpio_get(RIGHT_IND_SWITCH_PIN) == 0);

    if (left_active && !right_active) return SIG_LEFT;
    if (right_active && !left_active) return SIG_RIGHT;
    return SIG_NONE; // if neither or both return 0
}

static inline bool hazard_pressed(void) {
    // Active-high
    return gpio_get(HAZARD_SW_PIN);
}

static inline bool brake_on(void) {
    uint16_t adc_value = adc_read();
    // printf("brake adc = %u\n", adc_value);
    // printf("brake adc = %u\n", BRAKE_THRESHOLD);
    return (adc_value > BRAKE_THRESHOLD) ;
}

int main(void) {
    stdio_init_all();

    //adc init for brake
    adc_init();
    adc_gpio_init(BRAKE_SENSE_PIN);
    adc_select_input(BRAKE_ADC_CHANNEL);

    // onboard LED for testing
    const uint ONBOARD_LED = 17;
    gpio_init(ONBOARD_LED);
    gpio_set_dir(ONBOARD_LED, GPIO_OUT);
    gpio_put(ONBOARD_LED, 1);


    // init indicator switch gpios
    gpio_init(LEFT_IND_SWITCH_PIN);
    gpio_set_dir(LEFT_IND_SWITCH_PIN, GPIO_IN);

    gpio_init(RIGHT_IND_SWITCH_PIN);
    gpio_set_dir(RIGHT_IND_SWITCH_PIN, GPIO_IN);

    // init hazard button
    gpio_init(HAZARD_SW_PIN);
    gpio_set_dir(HAZARD_SW_PIN, GPIO_IN);

    // init wiper
    servo_init(WIPER_PIN);

    PIO pio = pio0;
    PIO brake_pio = pio1;

    // Use a different state machine per strip (4 strips = 4 SMs)
    const int sm_lr = 0; // left rear
    const int sm_lf = 1; // left front
    const int sm_rr = 2; // right rear
    const int sm_rf = 3; // right front

    const int sm_br = 0; //brake lights

    uint offset = pio_add_program(pio, &ws2812_program);
    uint offset1 = pio_add_program(brake_pio, &ws2812_program);

    ws2812_init(pio, sm_lr, offset, LEFT_REAR_LED_PIN);
    ws2812_init(pio, sm_lf, offset, LEFT_FRONT_LED_PIN);
    ws2812_init(pio, sm_rr, offset, RIGHT_REAR_LED_PIN);
    ws2812_init(pio, sm_rf, offset, RIGHT_FRONT_LED_PIN);
    ws2812_init(brake_pio, sm_br, offset1, BRAKE_LED_PIN);

    const uint32_t RED = grb_u32(0, 255, 0);
    const uint32_t OFF = grb_u32(0, 0, 0);

    bool blink_on = false;

    absolute_time_t next_toggle = make_timeout_time_ms(BLINK_MS);


    while (true) {
        
        uint32_t lr = OFF, lf = OFF, rr = OFF, rf = OFF, br = OFF;

        //brake lights logic
        bool brake = brake_on();
        br = (brake ? RED : OFF);

        if (absolute_time_diff_us(get_absolute_time(), next_toggle) <= 0) {
            blink_on = !blink_on;
            next_toggle = make_timeout_time_ms(BLINK_MS);
            gpio_put(ONBOARD_LED, blink_on);
        }

        bool haz = hazard_pressed();
        signal_t sig = read_signal();
        bool wipe = wiper_on();

        printf("wiper = %s\n", gpio_get(WIPER_SW_PIN) ? "true" : "false");

       // printf("brake = %s\n", brake ? "true" : "false");

       // printf("sig = %s\n", sig == SIG_LEFT ? "LEFT": sig == SIG_RIGHT ? "RIGHT": "NONE");

        // Default: all off

        if (haz) {
            // Hazards: all 4 blink in unison
            uint32_t c = (blink_on ? RED : OFF);
            lr = lf = rr = rf = c;
           // printf("hazards");
        } else if (sig == SIG_LEFT) {
          //  printf("blink left");
            lr = lf = (blink_on ? RED : OFF);
        
        } else if (sig == SIG_RIGHT) {
          //  printf("blink right");
            rr = rf = (blink_on ? RED : OFF);
        }
        
        // Push frame to all 4 strips
        strip_fill(brake_pio, sm_br, BRAKE_LED_COUNT, br);
        strip_fill(pio, sm_lr, REAR_LED_COUNT,  lr);
        strip_fill(pio, sm_lf, FRONT_LED_COUNT, lf);
        strip_fill(pio, sm_rr, REAR_LED_COUNT,  rr);
        strip_fill(pio, sm_rf, FRONT_LED_COUNT, rf);
        strip_fill(brake_pio, sm_br, BRAKE_LED_COUNT, br);

        // ---------------- WIPER LOGIC ----------------
        static bool wiper_initialized = false;
        static int current_us = WIPER_PARK_US;
        static int target_us = WIPER_LEFT_US;
        static absolute_time_t next_wiper_step = {0};

        if (!wiper_initialized) {
            current_us = WIPER_PARK_US;
            target_us = WIPER_LEFT_US;
            servo_set_us(WIPER_PIN, current_us);
            next_wiper_step = make_timeout_time_ms(WIPER_STEP_MS);
            wiper_initialized = true;
        }

        if (time_reached(next_wiper_step)) {
            next_wiper_step = make_timeout_time_ms(WIPER_STEP_MS);

            if (wipe) {
                // sweep between left and right
                if (current_us < target_us) {
                    current_us += WIPER_STEP_US;
                    if (current_us > target_us) current_us = target_us;
                } else if (current_us > target_us) {
                    current_us -= WIPER_STEP_US;
                    if (current_us < target_us) current_us = target_us;
                }

                if (current_us == target_us) {
                    if (target_us == WIPER_LEFT_US) {
                        target_us = WIPER_RIGHT_US;
                    } else {
                        target_us = WIPER_LEFT_US;
                    }
                }

                servo_set_us(WIPER_PIN, (uint16_t)current_us);

            } else {
                // park the wiper to one side when switch turns off
                if (current_us < WIPER_PARK_US) {
                    current_us += WIPER_STEP_US;
                    if (current_us > WIPER_PARK_US) current_us = WIPER_PARK_US;
                } else if (current_us > WIPER_PARK_US) {
                    current_us -= WIPER_STEP_US;
                    if (current_us < WIPER_PARK_US) current_us = WIPER_PARK_US;
                }

                servo_set_us(WIPER_PIN, (uint16_t)current_us);

                // when it turns back on, start sweeping away from park
                if (current_us == WIPER_PARK_US) {
                    target_us = (WIPER_PARK_US == WIPER_LEFT_US) ? WIPER_RIGHT_US : WIPER_LEFT_US;
                }
            }
        }
        sleep_ms(10);
    }
}