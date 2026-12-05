#include <stdbool.h>
#include <stdint.h>
#include "driver.h"
#ifdef AMR_USB_HID
#include "calibration.h"
#include "hid/settings_store.h"
#include "hid/usb_mouse.h"
#endif

#define REG(address) (*(volatile uint32_t *)(address))
#define RCC_AHBENR REG(0x40021014u)
#define RCC_APB2ENR REG(0x40021018u)
#define RCC_APB1ENR REG(0x4002101cu)
#define GPIOB_MODER REG(0x48000400u)
#define GPIOB_OTYPER REG(0x48000404u)
#define GPIOB_PUPDR REG(0x4800040cu)
#define GPIOB_IDR REG(0x48000410u)
#define GPIOB_BSRR REG(0x48000418u)
#define GPIOB_AFRL REG(0x48000420u)
#define I2C1_CR1 REG(0x40005400u)
#define I2C1_CR2 REG(0x40005404u)
#define I2C1_TIMINGR REG(0x40005410u)
#define I2C1_ISR REG(0x40005418u)
#define I2C1_ICR REG(0x4000541cu)
#define I2C1_RXDR REG(0x40005424u)
#define I2C1_TXDR REG(0x40005428u)
#define I2C_TXIS (1u << 1)
#define I2C_RXNE (1u << 2)
#define I2C_STOPF (1u << 5)
#define I2C_TC (1u << 6)
#define I2C_TCR (1u << 7)
#define I2C_BUSY (1u << 15)
#define I2C_ERRORS ((1u << 4) | (7u << 8))
#define I2C_START (1u << 13)
#define I2C_STOP (1u << 14)
#define I2C_READ (1u << 10)
#define I2C_RELOAD (1u << 24)
#define I2C_AUTOEND (1u << 25)
#define SYST_CSR REG(0xe000e010u)
#define SYST_RVR REG(0xe000e014u)
#define SYST_CVR REG(0xe000e018u)
#define SYSCFG_EXTICR2 REG(0x4001000cu)
#define EXTI_FTSR REG(0x4001040cu)
#define EXTI_PR REG(0x40010414u)
#define IRQ (1u << 5)
#define SCL (1u << 6)
#define SDA (1u << 7)
#define PINS (IRQ | SCL | SDA)
#define MAGIC 0x414d5231u
#define MAX_REPORT 512u
#define CAPTURE_CAPACITY 128u
typedef struct {
    uint32_t ack[4];
    uint32_t error;
} scan_result;

__attribute__((section(".mailbox")))
static volatile struct {
    uint32_t magic, done, no_pull, with_pull, idle_after;
    scan_result write_slow, write_fast, read_slow;
    uint32_t irq_edges, irq_level, samples;
    uint32_t command, address, length, status;
    uint32_t selector, selector_length;
    uint8_t report[MAX_REPORT];
    uint32_t capture_count, capture_errors;
    uint8_t capture[CAPTURE_CAPACITY][AMR_INPUT_SIZE + 1];
    uint32_t capture_attempts;
    uint32_t idle_padding, falling_latches, fixed_lengths;
    uint32_t hardware_i2c;
    // Host capture timestamps in 8 MHz SysTick cycles, modulo 2^32.
    uint32_t capture_ticks[CAPTURE_CAPACITY];
#ifdef AMR_USB_HID
    uint32_t usb_status, touch_status, pointer_reports, scroll_reports, two_finger_reports;
    uint32_t tap_left_reports, tap_right_reports, pan_reports;
#endif
} mailbox;

#ifdef AMR_USB_HID
extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;
static struct gesture gesture;
#endif

static void delay_us(uint32_t us)
{
    uint32_t start = SYST_CVR;
    while (((start - SYST_CVR) & 0xffffffu) < 8u * us) {}
}

static void drive_low(uint32_t pin)
{
    GPIOB_BSRR = pin << 16;
}

static void release(uint32_t pin)
{
    GPIOB_BSRR = pin;
}

static bool clock_high(uint32_t half_us)
{
    release(SCL);
    for (unsigned i = 0; i < 200; ++i) {
        if (GPIOB_IDR & SCL) {
            delay_us(half_us);
            return true;
        }
        delay_us(5);
    }
    return false;
}

static bool start(uint32_t half_us)
{
    release(SDA);
    delay_us(half_us);
    if (!clock_high(half_us) || !(GPIOB_IDR & SDA)) return false;
    drive_low(SDA);
    delay_us(half_us);
    drive_low(SCL);
    return true;
}

static bool stop(uint32_t half_us)
{
    drive_low(SDA);
    delay_us(half_us);
    bool ok = clock_high(half_us);
    release(SDA);
    delay_us(half_us);
    return ok && (GPIOB_IDR & SDA);
}

// 1 = ACK, 0 = NACK, -1 = clock timeout.
static int send_byte(uint8_t value, uint32_t half_us)
{
    for (unsigned bit = 0; bit < 8; ++bit) {
        if (value & 0x80) release(SDA); else drive_low(SDA);
        value <<= 1;
        delay_us(half_us);
        if (!clock_high(half_us)) return -1;
        drive_low(SCL);
    }
    release(SDA);
    delay_us(half_us);
    if (!clock_high(half_us)) return -1;
    int ack = !(GPIOB_IDR & SDA);
    drive_low(SCL);
    return ack;
}

static bool read_byte(uint8_t *value, bool ack, uint32_t half_us)
{
    release(SDA);
    *value = 0;
    for (unsigned bit = 0; bit < 8; ++bit) {
        delay_us(half_us);
        if (!clock_high(half_us)) return false;
        *value = (*value << 1) | !!(GPIOB_IDR & SDA);
        drive_low(SCL);
    }
    if (ack) drive_low(SDA);
    delay_us(half_us);
    if (!clock_high(half_us)) return false;
    drive_low(SCL);
    release(SDA);
    return true;
}

static void scan(volatile scan_result *result, bool read, uint32_t half_us)
{
    for (unsigned address = 8; address <= 0x77; ++address) {
        if (!start(half_us)) {
            result->error = 0x100 | address;
            break;
        }
        int ack = send_byte((address << 1) | read, half_us);
        if (ack == 1) {
            result->ack[address / 32] |= 1u << (address % 32);
            if (read) {
                uint8_t byte;
                if (!read_byte(&byte, false, half_us)) ack = -1;
            }
        }
        bool stopped = stop(half_us);
        if (ack < 0 || !stopped) {
            result->error = 0x200 | address;
            break;
        }
    }
}

static void select_i2c(bool hardware)
{
    const uint32_t bus_modes = (3u << 12) | (3u << 14);
    if (hardware) {
        RCC_APB1ENR |= 1u << 21;
        (void)RCC_APB1ENR;
        I2C1_CR1 = 0;
        // Default I2C1 clock is HSI at 8 MHz. Allow extra time for weak pull-ups.
        I2C1_TIMINGR = (9u << 20) | (2u << 16) | (41u << 8) | 55u;
        GPIOB_AFRL = (GPIOB_AFRL & 0x00ffffffu) | 0x11000000u;
        GPIOB_MODER = (GPIOB_MODER & ~bus_modes) | (2u << 12) | (2u << 14);
        I2C1_CR1 = 1;
    } else {
        release(SCL | SDA);
        GPIOB_MODER = (GPIOB_MODER & ~bus_modes) | (1u << 12) | (1u << 14);
        if (mailbox.hardware_i2c) I2C1_CR1 = 0;
    }
    mailbox.hardware_i2c = hardware;
}

static bool wait_i2c(uint32_t flag)
{
    uint32_t start = SYST_CVR;
    do {
        uint32_t state = I2C1_ISR;
        if (state & I2C_ERRORS) return false;
        if (state & flag) return true;
    } while (((start - SYST_CVR) & 0xffffffu) < 80000u);
    return false;
}

static uint32_t hardware_transfer(uint32_t address, const uint8_t *write,
                                  unsigned write_length, volatile uint8_t *read, uint32_t read_length)
{
    if (I2C1_ISR & I2C_BUSY) return 7;
    I2C1_ICR = I2C_ERRORS | I2C_STOPF;
    uint32_t address_bits = address << 1;
    uint32_t status = 0;
    if (write_length) {
        I2C1_CR2 = address_bits | I2C_START | (write_length << 16) |
                   (read_length ? 0 : I2C_AUTOEND);
        for (unsigned i = 0; i < write_length && !status; ++i) {
            if (wait_i2c(I2C_TXIS)) I2C1_TXDR = write[i];
            else status = 3;
        }
        if (read_length && !status && !wait_i2c(I2C_TC)) status = 3;
    }
    uint32_t start_read = I2C_START;
    for (uint32_t offset = 0; offset < read_length && !status;) {
        uint32_t remaining = read_length - offset;
        uint32_t count = remaining > 255 ? 255 : remaining;
        I2C1_CR2 = address_bits | I2C_READ | start_read | (count << 16) |
                   (remaining > count ? I2C_RELOAD : I2C_AUTOEND);
        for (uint32_t i = 0; i < count && !status; ++i) {
            if (wait_i2c(I2C_RXNE)) read[offset + i] = I2C1_RXDR;
            else status = 5;
        }
        offset += count;
        start_read = 0;
        if (offset < read_length && !status && !wait_i2c(I2C_TCR)) status = 5;
    }
    if (!status && !wait_i2c(I2C_STOPF)) status = 6;
    if (status) {
        // A NACK may already have generated STOP. Reset the peripheral on error.
        if ((I2C1_ISR & (I2C_BUSY | I2C_STOPF)) == I2C_BUSY) {
            I2C1_CR2 |= I2C_STOP;
            delay_us(100);
        }
        I2C1_CR1 = 0;
        delay_us(2);
        I2C1_CR1 = 1;
    }
    I2C1_ICR = I2C_ERRORS | I2C_STOPF;
    return status;
}

static uint32_t transfer(void *context, uint8_t address, const uint8_t *write, unsigned write_length,
                         volatile uint8_t *read, unsigned read_length)
{
    (void)context;
    const uint32_t half_us = 20;
    if (address < 8 || address > 0x77 || read_length > MAX_REPORT ||
        (!write_length && !read_length)) return 1;
    if (mailbox.hardware_i2c) return hardware_transfer(address, write, write_length, read, read_length);
    if (!start(half_us)) return 2;
    uint32_t result = 0;
    if (write_length) {
        if (send_byte(address << 1, half_us) != 1) result = 3;
        for (unsigned i = 0; i < write_length && !result; ++i) {
            if (send_byte(write[i], half_us) != 1) result = 3;
        }
        if (!result && read_length && !start(half_us)) result = 2;
    }
    if (read_length && !result && send_byte((address << 1) | 1u, half_us) != 1) result = 4;
    for (unsigned i = 0; i < read_length && !result; ++i) {
        uint8_t byte;
        if (!read_byte(&byte, i + 1 < read_length, half_us)) result = 5;
        else read[i] = byte;
    }
    if (!stop(half_us) && !result) result = 6;
    return result;
}

static const struct amr_bus touch_bus = {.transfer = transfer};

static uint32_t read_report(uint32_t address, uint32_t length, uint32_t selector,
                            uint32_t selector_length)
{
    if (address < 8 || address > 0x77 || !length || selector_length > 2) return 1;
    const uint8_t bytes[] = {selector, selector >> 8};
    return transfer(0, address, bytes, selector_length, mailbox.report, length);
}

static void capture_input(bool irq_asserted, uint32_t ticks)
{
    uint32_t status = amr_read_input(&touch_bus, mailbox.report);
    ++mailbox.capture_attempts;
    if (status) {
        ++mailbox.capture_errors;
        return;
    }
    struct amr_input input = amr_classify_input(mailbox.report, irq_asserted);
    switch (input.kind) {
    case AMR_INPUT_IDLE: return;
    case AMR_INPUT_PADDING:
        ++mailbox.idle_padding;
        return;
    case AMR_INPUT_INVALID:
        ++mailbox.capture_errors;
        return;
    case AMR_INPUT_REPORT: break;
    }
    if (input.fixed_length) ++mailbox.fixed_lengths;
    unsigned length = input.length;
    unsigned slot = mailbox.capture_count % CAPTURE_CAPACITY;
    mailbox.capture[slot][0] = length;
    for (unsigned i = 0; i < length; ++i) mailbox.capture[slot][1 + i] = mailbox.report[i];
    mailbox.capture_ticks[slot] = ticks;
    ++mailbox.capture_count;
#ifdef AMR_USB_HID
    if (length == AMR_INPUT_SIZE && input.id == AMR_TOUCH_INPUT_ID) {
        uint8_t frame[AMR_INPUT_SIZE];
        for (unsigned i = 0; i < sizeof frame; ++i) frame[i] = mailbox.report[i];
        frame[0] = AMR_INPUT_SIZE;
        frame[1] = 0;
        struct mouse_motion motion = gesture_feed(&gesture, frame, ticks);
        if (motion.dx || motion.dy) ++mailbox.pointer_reports;
        if (motion.wheel) ++mailbox.scroll_reports;
        if (motion.pan) ++mailbox.pan_reports;
        if (gesture.count == 2) ++mailbox.two_finger_reports;
        mouse_usb_push(motion);
    }
#endif
}

void Reset_Handler(void)
{
    __asm volatile ("cpsid i");
#ifdef AMR_USB_HID
    const uint32_t *source = &_sidata;
    for (uint32_t *dest = &_sdata; dest < &_edata;) *dest++ = *source++;
    for (uint32_t *dest = &_sbss; dest < &_ebss;) *dest++ = 0;
#endif
    for (unsigned i = 0; i < sizeof mailbox; ++i)
        ((volatile uint8_t *)&mailbox)[i] = 0;
    mailbox.magic = MAGIC;
    // After reset, SYSCLK is the internal 8 MHz oscillator.
    SYST_RVR = 0xffffffu;
    SYST_CVR = 0;
    SYST_CSR = 5;
    RCC_AHBENR |= 1u << 18;
    (void)RCC_AHBENR;
    GPIOB_MODER &= ~(3u << 10 | 3u << 12 | 3u << 14);
    GPIOB_PUPDR &= ~(3u << 10 | 3u << 12 | 3u << 14);
    delay_us(2000);
    mailbox.no_pull = GPIOB_IDR & PINS;
    GPIOB_OTYPER |= SCL | SDA;
    release(SCL | SDA);
    GPIOB_PUPDR |= 1u << 12 | 1u << 14;
#ifdef AMR_USB_HID
    // The touchpad asserts INT low when an input report is ready.
    GPIOB_PUPDR |= 1u << 10;
#endif
    GPIOB_MODER |= 1u << 12 | 1u << 14;
    delay_us(2000);
    mailbox.with_pull = GPIOB_IDR & PINS;
    scan(&mailbox.write_slow, false, 100);
    scan(&mailbox.write_fast, false, 20);
    scan(&mailbox.read_slow, true, 100);
    mailbox.idle_after = GPIOB_IDR & PINS;
    RCC_APB2ENR |= 1u;
    (void)RCC_APB2ENR;
    SYSCFG_EXTICR2 = (SYSCFG_EXTICR2 & ~(0xfu << 4)) | (1u << 4);
    EXTI_FTSR |= IRQ;
    EXTI_PR = IRQ;
    mailbox.irq_level = !!(GPIOB_IDR & IRQ);
#ifdef AMR_USB_HID
    select_i2c(true);
    unsigned boot_step = 0;
    uint32_t boot_at = 4000000u;
    mailbox.touch_status = 0xffffffffu;
    amr_settings_init();
    gesture_init(&gesture, amr_active_settings, (struct amr_button_profile){
        .split_x = AMR_SPLIT_X, .deadband_x = AMR_DEADBAND_X, .min_y = AMR_MIN_Y,
        .lookback_ms = AMR_LOOKBACK_MS, .pending_ms = AMR_PENDING_MS,
    });
    mouse_usb_init();
#endif
    mailbox.done = 1;
    uint32_t previous_tick = SYST_CVR;
    uint32_t ticks = 0;
    for (;;) {
        uint32_t tick = SYST_CVR;
        ticks += (previous_tick - tick) & 0xffffffu;
        previous_tick = tick;
#ifdef AMR_USB_HID
        uint8_t tapped = gesture_idle(&gesture, ticks);
        mouse_usb_push((struct mouse_motion){.buttons = gesture_buttons(&gesture)});
        if (tapped) {
            if (tapped == 1) ++mailbox.tap_left_reports;
            else ++mailbox.tap_right_reports;
            mouse_usb_tap(tapped);
        }
        if (mouse_usb_poll(ticks)) gesture_set_settings(&gesture, amr_active_settings);
        mailbox.usb_status = mouse_usb_status();
        if (boot_step < AMR_BOOT_STEPS && (int32_t)(ticks - boot_at) >= 0 && !mailbox.command) {
            uint32_t status = amr_boot_step(&touch_bus, boot_step, mailbox.report);
            if (status) {
                mailbox.touch_status = (boot_step << 16) | status;
                boot_step = 0;
                boot_at = ticks + 2000000u;
            } else {
                boot_at = ticks + 8000u * amr_boot_delay_ms[boot_step++];
                if (boot_step == AMR_BOOT_STEPS) {
                    mailbox.touch_status = 0;
                    mailbox.command = 3;
                }
            }
        }
#endif
        uint32_t irq_level = !!(GPIOB_IDR & IRQ);
        bool falling = (EXTI_PR & IRQ) != 0;
        if (falling) {
            EXTI_PR = IRQ;
            ++mailbox.falling_latches;
        }
        if (irq_level != mailbox.irq_level) {
            ++mailbox.irq_edges;
            mailbox.irq_level = irq_level;
        }
        ++mailbox.samples;
        if (mailbox.command == 1) {
            mailbox.status = read_report(mailbox.address, mailbox.length,
                                         mailbox.selector, mailbox.selector_length);
            mailbox.command = 0;
        } else if (mailbox.command == 2) {
            mailbox.status = amr_hid_command(&touch_bus, mailbox.selector == 1 ? 1 : 8);
            mailbox.command = 0;
        } else if ((mailbox.command == 3 && (!irq_level || falling)) || mailbox.command == 7) {
            capture_input(mailbox.command == 3 && (!irq_level || falling), ticks);
            delay_us(1000);
        } else if (mailbox.command == 4) {
            mailbox.capture_count = 0;
            mailbox.capture_errors = 0;
            mailbox.capture_attempts = 0;
            mailbox.idle_padding = 0;
            mailbox.fixed_lengths = 0;
            mailbox.command = 0;
        } else if (mailbox.command == 5) {
            mailbox.status = amr_get_report(&touch_bus, 3, mailbox.selector, mailbox.report, mailbox.length);
            mailbox.command = 0;
        } else if (mailbox.command == 6) {
            uint32_t mode = mailbox.selector;
            mailbox.status = (mode == 0 || mode == 3) ?
                             amr_set_feature_byte(&touch_bus, AMR_INPUT_MODE_ID, mode) : 1;
            mailbox.command = 0;
        } else if (mailbox.command == 8) {
            mailbox.status = amr_set_feature_byte(&touch_bus, AMR_REPORT_SWITCHES_ID, 3);
            mailbox.command = 0;
        } else if (mailbox.command == 9) {
            mailbox.status = amr_get_report(&touch_bus, 1, mailbox.selector, mailbox.report, mailbox.length);
            mailbox.command = 0;
        } else if (mailbox.command == 10) {
            mailbox.status = mailbox.selector > 1;
            if (!mailbox.status) select_i2c(mailbox.selector != 0);
            mailbox.command = 0;
        }
        delay_us(10);
    }
}

void Default_Handler(void)
{
    for (;;) {}
}

__attribute__((section(".vectors"), used))
static const uintptr_t vectors[16] = {
    0x20004000u, (uintptr_t)Reset_Handler,
    (uintptr_t)Default_Handler, (uintptr_t)Default_Handler,
};
