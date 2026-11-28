/**
 * Copyright (C) 2026 Chris January
 *
 * ESP8266 AT command interface for nextp8
 */

/* Uncomment to print "[esp] ..." diagnostics to the Pi UART console:
 * the rate found by the baud sync, whether the ESP accepted 115200, and
 * which _esp_init step failed. */
// #define ESP_DEBUG

/* Uncomment (together with ESP_DEBUG) to also echo every byte of ESP
 * traffic: bytes sent after "> ", bytes received after "< ", non-printable
 * bytes as '.'.  Echoing slows reading enough to overflow the ESP RX FIFO
 * during bulk transfers, so use it only for AT command debugging. */
// #define ESP_DEBUG_ECHO

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include "nextp8.h"
#include "mmio.h"

/* ESP_CTRL register bits */
/* Read bits: 1=dr (data ready), 2=rd (ready), 4=ra, 8=wa */
/* Write bits: 1=w (write strobe), 2=r (read strobe) */
#define ESP_CTRL_DATA_READY  0x01  /* Read: data ready */
#define ESP_CTRL_READY       0x02  /* Read: ready */
#define ESP_CTRL_WRITE_STROBE 0x01 /* Write: write strobe */
#define ESP_CTRL_READ_STROBE  0x02 /* Write: read strobe */

/* AT command timeout (in microseconds) */
#define AT_TIMEOUT_US 5000000  /* 5 seconds */

/* Buffer size for AT responses */
#define AT_RESPONSE_BUF_SIZE 512

/* ESP8266 initialization state */
static bool esp_initialized = false;

/* Total bytes received from the ESP8266 since boot (wraps around) */
uint32_t _esp_rx_bytes = 0;

#ifdef ESP_DEBUG
/* Direction of the last byte echoed (false = read, true = write) */
static bool esp_debug_write_direction = false;

#ifdef ESP_DEBUG_ECHO
static void esp_debug_echo(bool write, unsigned char byte)
{
    if (write != esp_debug_write_direction) {
        _uart_write(write ? "\n> " : "\n< ", 3);
        esp_debug_write_direction = write;
    }
    if (byte == '\r')
        _uart_write("\\r", 2);
    else if (byte == '\n')
        _uart_write("\\n", 2);
    else
        _uart_putchar((byte >= 32 && byte < 127) ? byte : '.');
}
#endif

static void esp_debug_str(const char *str)
{
    _uart_write(str, strlen(str));
}

static void esp_debug_uint(unsigned long v)
{
    char buf[12];
    int i = sizeof(buf);
    buf[--i] = '\0';
    do {
        buf[--i] = '0' + (char)(v % 10);
        v /= 10;
    } while (v && i > 0);
    esp_debug_str(&buf[i]);
}

/* Start a diagnostic line, on a line of its own */
static void esp_debug_begin(void)
{
    esp_debug_str("\n[esp] ");
    /* Force a fresh "> "/"< " marker after the message */
    esp_debug_write_direction = !esp_debug_write_direction;
}

#ifdef ESP_DEBUG_ECHO
#define ESP_DEBUG_ECHO_BYTE(write, byte) esp_debug_echo(write, byte)
#else
#define ESP_DEBUG_ECHO_BYTE(write, byte) ((void)0)
#endif
#else
#define ESP_DEBUG_ECHO_BYTE(write, byte) ((void)0)
#endif

/* Write a single byte to ESP8266 UART */
int _esp_write_byte(unsigned char byte)
{
    unsigned timeout = 10000;

    /* Write data */
    MMIO_REG8(_ESP_DATA) = byte;

    /* Wait for ready (bit 2) */
    while (!(MMIO_REG8(_ESP_CTRL) & ESP_CTRL_READY)) {
        if (--timeout == 0) {
            errno = EIO;
            return -1;
        }
    }

    /* Pulse write strobe (bit 0) */
    MMIO_REG8(_ESP_CTRL) = ESP_CTRL_WRITE_STROBE;
    MMIO_REG8(_ESP_CTRL) = ESP_CTRL_WRITE_STROBE;
    MMIO_REG8(_ESP_CTRL) = ESP_CTRL_WRITE_STROBE;
    MMIO_REG8(_ESP_CTRL) = 0;

    ESP_DEBUG_ECHO_BYTE(true, byte);

    return 0;
}

/* Read a single byte from ESP8266 UART */
int _esp_read_byte(unsigned char *byte, unsigned timeout_us)
{
    uint64_t start_time = MMIO_REG64(_UTIMER_1MHZ);
    unsigned loop_count = 0;

    /* Wait for data ready (bit 1) */
    while (1) {
        if (MMIO_REG8(_ESP_CTRL) & ESP_CTRL_DATA_READY) {
            *byte = MMIO_REG8(_ESP_DATA);

            /* Pulse read strobe (bit 1) */
            MMIO_REG8(_ESP_CTRL) = ESP_CTRL_READ_STROBE;
            MMIO_REG8(_ESP_CTRL) = ESP_CTRL_READ_STROBE;
            MMIO_REG8(_ESP_CTRL) = ESP_CTRL_READ_STROBE;
            MMIO_REG8(_ESP_CTRL) = 0;

            ESP_DEBUG_ECHO_BYTE(false, *byte);
            _esp_rx_bytes++;

            return 0;
        }

        uint64_t elapsed = MMIO_REG64(_UTIMER_1MHZ) - start_time;
        if (elapsed >= timeout_us) {
            errno = ETIMEDOUT;
            return -1;
        }

        loop_count++;
    }
}

/* Write a string to ESP8266 */
int _esp_write_string(const char *str)
{
    while (*str) {
        if (_esp_write_byte(*str++) < 0) {
            return -1;
        }
    }
    return 0;
}

/* Read a line from ESP8266 (terminated by \r\n) */
int _esp_read_line(char *buffer, size_t buf_size, unsigned timeout_us)
{
    size_t pos = 0;
    unsigned char ch;
    uint64_t start_time = MMIO_REG64(_UTIMER_1MHZ);

    while (pos < buf_size - 1) {
        uint64_t elapsed = MMIO_REG64(_UTIMER_1MHZ) - start_time;
        if (elapsed >= timeout_us) {
            buffer[pos] = '\0';
            errno = ETIMEDOUT;
            return -1;
        }
        unsigned remaining_timeout = (timeout_us > elapsed) ? (timeout_us - elapsed) : 0;
        if (_esp_read_byte(&ch, remaining_timeout) < 0) {
            buffer[pos] = '\0';
            return -1;
        }

        if (ch == '\n') {
            /* Strip trailing \r if present */
            if (pos > 0 && buffer[pos - 1] == '\r') {
                buffer[pos - 1] = '\0';
            } else {
                buffer[pos] = '\0';
            }
            return pos;
        }

        buffer[pos++] = ch;
    }

    buffer[buf_size - 1] = '\0';
    errno = EOVERFLOW;
    return -1;
}

/* Wait for an expected response */
int _esp_wait_for_response(const char *expected_response, unsigned timeout_us)
{
    char response[AT_RESPONSE_BUF_SIZE];

    /* Read response lines until we find the expected response or timeout */
    uint64_t start_time = MMIO_REG64(_UTIMER_1MHZ);

    while (1) {
        uint64_t elapsed = MMIO_REG64(_UTIMER_1MHZ) - start_time;
        if (elapsed >= timeout_us) {
            errno = ETIMEDOUT;
            return -1;
        }

        if (_esp_read_line(response, sizeof(response), timeout_us - elapsed) < 0) {
            return -1;
        }

        /* Check for expected response */
        if (expected_response && strstr(response, expected_response) != NULL) {
            return 0;
        }

        /* Check for error */
        if (strcmp(response, "ERROR") == 0 || strcmp(response, "FAIL") == 0) {
            errno = EIO;
            return -1;
        }
    }

    return 0;
}

/* Send AT command and wait for expected response */
int _esp_send_at_command(const char *cmd, const char *expected_response, unsigned timeout_us)
{
    /* Send command */
    if (_esp_write_string(cmd) < 0) {
        return -1;
    }
    if (_esp_write_string("\r\n") < 0) {
        return -1;
    }

    return _esp_wait_for_response(expected_response, timeout_us);
}

/* Wait for a specific prompt from ESP8266 */
int _esp_wait_for_prompt(const char *prompt, unsigned timeout_us)
{
    size_t prompt_len = strlen(prompt);
    size_t pos = 0;
    unsigned char ch;
    uint64_t start_time = MMIO_REG64(_UTIMER_1MHZ);

    while (pos < prompt_len) {
        uint64_t elapsed = MMIO_REG64(_UTIMER_1MHZ) - start_time;
        if (elapsed >= timeout_us) {
            errno = ETIMEDOUT;
            return -1;
        }
        if (_esp_read_byte(&ch, timeout_us - elapsed) < 0) {
            return -1;
        }

        /* On a mismatch, fall back to the longest prefix of the prompt
           that is still a suffix of the bytes matched so far, so that
           e.g. ">> " is recognised when waiting for "> ". */
        while (pos > 0 && ch != prompt[pos]) {
            size_t k = pos - 1;
            while (k > 0 && memcmp(prompt, prompt + pos - k, k) != 0)
                k--;
            pos = k;
        }
        if (ch == prompt[pos]) {
            pos++;
        }
    }

    return 0;
}

/* ------------------------------------------------------------------------
 * Baud rate synchronisation
 *
 * The ESP8266 may be at any UART rate when we first talk to it (factory
 * default, or changed by an earlier program).  _esp_set_baud_rate() finds the
 * current rate, centres the host UART on it, commands 115,200 bps with
 * AT+UART_CUR (falling back to AT+UART_DEF / AT+UART), then re-detects at
 * 115,200.  See ESP8266_BAUD_RATE_SYNC.md in nextp8-dev.
 * ------------------------------------------------------------------------ */

/* ESP UART reference clock: clk_sys, 11 MHz.  The bit period is
   ESP_BAUD_DIV clk_sys cycles. */
#define ESP_UART_CLOCK       11000000UL
#define ESP_TARGET_BPS       115200UL
#define ESP_DIV_MIN          5
#define ESP_DIV_MAX          32767      /* 15-bit register: ~336 bps */

/* Fixed allowance for the firmware to start responding (microseconds).
   The guide uses 5 ms; the first character gets more time (see §3.4). */
#define ESP_FW_RESPONSE_US   5000
#define ESP_FIRST_CHAR_US    50000

/* The UART bit counters count up and only reload on equality, so lowering
   the divisor below the current count makes them wrap (at most 2^16 cycles
   of clk_sys, ~6 ms) before the new rate takes effect. */
#define ESP_DIV_SETTLE_US    6000

#define ESP_SYNC_LINE_SIZE   64

static unsigned esp_cur_div = 95;
static unsigned long esp_cur_bps = ESP_UART_CLOCK / 95;
static unsigned esp_tx_pending;           /* bytes sent since last divisor change */
static uint64_t esp_tx_last_us;
static bool esp_rx_seen;                  /* any byte received during detection */

static unsigned esp_divisor(unsigned long bps)
{
    unsigned long d = (ESP_UART_CLOCK + bps / 2) / bps;
    if (d < ESP_DIV_MIN) d = ESP_DIV_MIN;
    if (d > ESP_DIV_MAX) d = ESP_DIV_MAX;
    return (unsigned)d;
}

static unsigned long esp_bps(unsigned div)
{
    return ESP_UART_CLOCK / div;
}

static uint64_t esp_now_us(void)
{
    return MMIO_REG64(_UTIMER_1MHZ);
}

static void esp_delay_us(uint64_t us)
{
    uint64_t start = esp_now_us();
    while (esp_now_us() - start < us) { }
}

/* Inter-character timeout at the current rate: 20 bit periods plus a fixed
   firmware allowance. */
static unsigned esp_char_timeout_us(void)
{
    return (unsigned)(20000000UL / esp_cur_bps) + ESP_FW_RESPONSE_US;
}

static void esp_tx(const char *str)
{
    size_t n = strlen(str);
    _esp_write_string(str);
    esp_tx_pending += n;
    esp_tx_last_us = esp_now_us();
}

/* Program the host divisor.  Waits for bytes already queued at the old rate
   to leave the TX FIFO first, so the ESP does not receive a truncated frame. */
static void esp_set_div(unsigned div)
{
    if (div < ESP_DIV_MIN) div = ESP_DIV_MIN;
    if (div > ESP_DIV_MAX) div = ESP_DIV_MAX;
    if (esp_tx_pending) {
        /* 10 bits per byte, plus one spare character. */
        uint64_t drain_us = (uint64_t)(esp_tx_pending + 1) * 10000000UL / esp_cur_bps;
        uint64_t since = esp_now_us() - esp_tx_last_us;
        if (since < drain_us)
            esp_delay_us(drain_us - since);
        esp_tx_pending = 0;
    }
    if (div == esp_cur_div)
        return;
    MMIO_REG16(_ESP_BAUD_DIV) = div;
    if (div < esp_cur_div)
        esp_delay_us(ESP_DIV_SETTLE_US);
    esp_cur_div = div;
    esp_cur_bps = esp_bps(div);
}

/* Read one line (terminated by '\n') into buf, with the '\r\n' stripped.
   The timeout applies between characters; the first character gets
   first_us.  Returns 1 for a complete line, 0 on timeout (buf holds any
   partial line), 2 if the buffer filled before '\n'. */
static int esp_readline(char *buf, size_t size, unsigned first_us)
{
    size_t pos = 0;
    unsigned timeout = first_us;
    unsigned char ch;

    buf[0] = '\0';
    for (;;) {
        if (_esp_read_byte(&ch, timeout) < 0)
            return 0;
        esp_rx_seen = true;
        timeout = esp_char_timeout_us();
        if (ch == '\n') {
            if (pos > 0 && buf[pos - 1] == '\r')
                pos--;
            buf[pos] = '\0';
            return 1;
        }
        buf[pos++] = ch;
        buf[pos] = '\0';
        if (pos >= size - 1)
            return 2;
    }
}

/* Discard everything until the line goes quiet. */
static void esp_flush(unsigned first_us)
{
    char buf[ESP_SYNC_LINE_SIZE];
    while (esp_readline(buf, sizeof(buf), first_us) != 0)
        first_us = esp_char_timeout_us();
}

/* Read lines until the line goes quiet.  Returns true if the final status
   line (OK / ERROR / FAIL) was OK.  Echoes, blank lines, garbage and
   unsolicited messages such as "WIFI GOT IP" are ignored. */
static bool esp_response_ok(void)
{
    char buf[ESP_SYNC_LINE_SIZE];
    bool ok = false;
    unsigned first = ESP_FIRST_CHAR_US + esp_char_timeout_us();
    int r;

    while ((r = esp_readline(buf, sizeof(buf), first)) != 0) {
        first = esp_char_timeout_us();
        if (r != 1)
            continue;
        if (strcmp(buf, "OK") == 0)
            ok = true;
        else if (strcmp(buf, "ERROR") == 0 || strcmp(buf, "FAIL") == 0)
            ok = false;
    }
    return ok;
}

/* Send a command with a leading line terminator (to close any garbage
   already in the ESP's line buffer) and check the final status. */
static bool esp_command_ok(const char *cmd)
{
    esp_tx("\r\n");
    esp_tx(cmd);
    esp_tx("\r\n");
    return esp_response_ok();
}

/* Probe at the given divisor. */
static bool esp_test_div(unsigned div)
{
    esp_set_div(div);
    return esp_command_ok("AT");
}

/* Ask the ESP for its actual rate.  Returns 0 if not supported. */
static unsigned long esp_query_bps(const char *cmd, const char *prefix)
{
    char buf[ESP_SYNC_LINE_SIZE];
    size_t plen = strlen(prefix);
    unsigned long bps = 0;
    unsigned first = ESP_FIRST_CHAR_US + esp_char_timeout_us();
    int r;

    esp_flush(esp_char_timeout_us());
    esp_tx("\r\n");
    esp_tx(cmd);
    esp_tx("\r\n");
    while ((r = esp_readline(buf, sizeof(buf), first)) != 0) {
        first = esp_char_timeout_us();
        if (r == 1 && bps == 0 && strncmp(buf, prefix, plen) == 0) {
            const char *p = buf + plen;
            unsigned long v = 0;
            while (*p >= '0' && *p <= '9')
                v = v * 10 + (unsigned long)(*p++ - '0');
            bps = v;
        }
    }
    return bps;
}

/* Binary search in divisor space for the edge of the working window,
   starting from a known-good and a known-bad divisor. */
static unsigned esp_bsearch_edge(unsigned good, unsigned bad)
{
    while (good != bad && good + 1 != bad && bad + 1 != good) {
        unsigned next = (good + bad) / 2;
        if (esp_test_div(next))
            good = next;
        else
            bad = next;
    }
    return good;
}

/* Centre the host on the ESP's actual rate, given a working divisor.
   Leaves the host programmed with the result. */
static void esp_finetune(unsigned div)
{
    unsigned long bps;

    esp_set_div(div);
    bps = esp_query_bps("AT+UART_CUR?", "+UART_CUR:");
    if (bps == 0)
        bps = esp_query_bps("AT+UART?", "+UART:");
    if (bps != 0) {
        unsigned d = esp_divisor(bps);
        /* Only trust the report if it is close to where we found it. */
        if (d * 5 >= div * 4 && d * 4 <= div * 5) {
            esp_set_div(d);
            if (esp_command_ok("AT"))
                return;
        }
    }

    /* No usable query: measure both edges and take the midpoint. */
    {
        unsigned lo_bad = div * 4 / 5;
        unsigned hi_bad = div * 5 / 4;
        unsigned lo, hi;
        if (lo_bad < ESP_DIV_MIN) lo_bad = ESP_DIV_MIN;
        if (hi_bad > ESP_DIV_MAX) hi_bad = ESP_DIV_MAX;
        lo = esp_bsearch_edge(div, lo_bad);
        hi = esp_bsearch_edge(div, hi_bad);
        esp_set_div((lo + hi) / 2);
    }
}

/* Find a divisor at which the ESP answers.  Returns 0 if none found. */
static unsigned esp_detect(unsigned long guess)
{
    static const unsigned long common[] = {
        115200, 9600, 2000000, 1000000, 1152000, 57600, 19200, 31250, 74880
    };
    static const unsigned long ranges[][2] = {
        { 1000000, 2000000 },
        {  115200, 1000000 },
        {     336,   19200 },
        {   19200,  115200 },
    };
    unsigned i;

    if (guess && esp_test_div(esp_divisor(guess)))
        return esp_cur_div;

    for (i = 0; i < sizeof(common) / sizeof(common[0]); i++) {
        if (common[i] == guess)
            continue;
        if (esp_test_div(esp_divisor(common[i])))
            return esp_cur_div;
    }

    /* At a wrong rate the ESP still answers our garbage with garbage.
       Complete silence means there is no ESP: skip the long sweep. */
    if (!esp_rx_seen)
        return 0;

    for (i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++) {
        unsigned long bps = ranges[i][1];
        unsigned last = 0;
        while (bps >= ranges[i][0]) {
            unsigned d = esp_divisor(bps);
            if (d != last) {
                last = d;
                if (esp_test_div(d))
                    return d;
            }
            bps = bps * 80 / 81;
        }
    }
    return 0;
}

/* Detect and fine-tune.  Returns true if the ESP answers afterwards. */
static bool esp_detect_and_tune(unsigned long guess)
{
    unsigned div = esp_detect(guess);
#ifdef ESP_DEBUG
    esp_debug_begin();
    if (div == 0) {
        esp_debug_str(esp_rx_seen ? "no reply at any rate"
                                  : "nothing received: no ESP?");
    } else {
        esp_debug_str("answers at divisor ");
        esp_debug_uint(div);
        esp_debug_str(" (");
        esp_debug_uint(esp_bps(div));
        esp_debug_str(" bps)");
    }
#endif
    if (div == 0)
        return false;
    esp_finetune(div);
#ifdef ESP_DEBUG
    esp_debug_begin();
    esp_debug_str("tuned to divisor ");
    esp_debug_uint(esp_cur_div);
    esp_debug_str(" (");
    esp_debug_uint(esp_cur_bps);
    esp_debug_str(" bps)");
#endif
    return true;
}

static bool esp_div_is_target(unsigned div)
{
    /* Within ~1% of the target: no point changing anything. */
    unsigned target = esp_divisor(ESP_TARGET_BPS);
    unsigned diff = div > target ? div - target : target - div;
    return diff * 100 <= target;
}

/* Bring the ESP8266 and the host UART to 115,200 bps 8N1.
   Returns 0 on success; on failure the host is left at 115,200 and
   -1 is returned with errno set to ENODEV. */
int _esp_set_baud_rate(void)
{
    static const char *const set_cmds[] = {
        "AT+UART_CUR=115200,8,1,0,0",
        "AT+UART_DEF=115200,8,1,0,0",
        "AT+UART=115200,8,1,0,0",
    };
    bool sent = false;
    unsigned i;

    /* ESP_BAUD_DIV is write-only.  esp_cur_div tracks it (95 after reset);
       write it anyway so the host and our bookkeeping agree. */
    esp_tx_pending = 0;
    MMIO_REG16(_ESP_BAUD_DIV) = esp_cur_div;
    esp_cur_bps = esp_bps(esp_cur_div);
    esp_rx_seen = false;

    /* Discard boot noise and stale replies, using the slowest timeout. */
    esp_flush(ESP_FIRST_CHAR_US + 20000000UL / 336);

    if (!esp_detect_and_tune(ESP_TARGET_BPS))
        goto fail;

    if (esp_div_is_target(esp_cur_div))
        return 0;

    /* Command the change.  The OK comes back at the old rate. */
    if (!esp_command_ok("AT"))
        goto fail;
    for (i = 0; i < sizeof(set_cmds) / sizeof(set_cmds[0]); i++) {
        if (esp_command_ok(set_cmds[i])) {
            sent = true;
            break;
        }
    }
#ifdef ESP_DEBUG
    esp_debug_begin();
    if (sent) {
        esp_debug_str("rate change accepted: ");
        esp_debug_str(set_cmds[i]);
    } else {
        esp_debug_str("rate change rejected");
    }
#endif
    if (!sent)
        goto fail;

    /* Move the host and verify (and re-centre) at the new rate. */
    if (esp_detect_and_tune(ESP_TARGET_BPS) && esp_div_is_target(esp_cur_div))
        return 0;

fail:
#ifdef ESP_DEBUG
    esp_debug_begin();
    esp_debug_str("baud sync failed, forcing 115200");
#endif
    esp_set_div(esp_divisor(ESP_TARGET_BPS));
    esp_flush(esp_char_timeout_us());
    errno = ENODEV;
    return -1;
}

/* Initialize ESP8266 module */
#ifdef ESP_DEBUG
static int esp_init_step(const char *cmd)
{
    int ret = _esp_send_at_command(cmd, "OK", AT_TIMEOUT_US);
    if (ret < 0) {
        int saved_errno = errno;
        esp_debug_begin();
        esp_debug_str("init: ");
        esp_debug_str(cmd);
        esp_debug_str(" failed, errno ");
        esp_debug_uint((unsigned long)saved_errno);
        errno = saved_errno;
    }
    return ret;
}
#else
#define esp_init_step(cmd) _esp_send_at_command(cmd, "OK", AT_TIMEOUT_US)
#endif

int _esp_init(void)
{
    if (esp_initialized) {
        return 0;
    }

#ifdef ESP_DEBUG
    esp_debug_begin();
    esp_debug_str("init: syncing baud rate");
#endif

    /* Find the ESP's current rate and bring it (and us) to 115200 */
    if (_esp_set_baud_rate() < 0) {
#ifdef ESP_DEBUG
        esp_debug_begin();
        esp_debug_str("init: baud sync failed");
#endif
        return -1;
    }

    /* Test AT communication */
    if (esp_init_step("AT") < 0) {
        errno = ENODEV;
        return -1;
    }

    /* Disable echo */
    if (esp_init_step("ATE0") < 0) {
        return -1;
    }

    /* Set Wi-Fi mode to station (1) */
    if (esp_init_step("AT+CWMODE=1") < 0) {
        return -1;
    }

    /* Enable single connection mode */
    if (esp_init_step("AT+CIPMUX=0") < 0) {
        return -1;
    }

#ifdef ESP_DEBUG
    esp_debug_begin();
    esp_debug_str("init: OK");
#endif

    esp_initialized = true;
    return 0;
}
