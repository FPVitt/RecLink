#include "applog.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#define RING_MAGIC 0xA9106002u

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
// The ring lives in RTC memory, which survives watchdog, panic, brown-out and software
// resets (not a full power loss): the last lines before a crash are still there after the
// reboot. A power-on reset, or garbage that fails the checks, starts it empty.
static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    uint32_t head;                      // next write index
    uint32_t wrapped;
    char     ring[APPLOG_RING_BYTES];
} s_rtc;
static vprintf_like_t s_prev;  // chain to the original (UART/USB) sink

static void ring_put(const char *s, int n)
{
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < n; i++) {
        s_rtc.ring[s_rtc.head] = s[i];
        if (++s_rtc.head >= APPLOG_RING_BYTES) { s_rtc.head = 0; s_rtc.wrapped = 1; }
    }
    portEXIT_CRITICAL(&s_mux);
}

static int applog_vprintf(const char *fmt, va_list ap)
{
    char line[192];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(line, sizeof(line), fmt, ap2);
    va_end(ap2);
    if (n > 0) {
        ring_put(line, n > (int)sizeof(line) ? (int)sizeof(line) : n);
    }
    return s_prev ? s_prev(fmt, ap) : n;
}

static const char *reset_name(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:   return "power-on";
    case ESP_RST_EXT:       return "external";
    case ESP_RST_SW:        return "software restart";
    case ESP_RST_PANIC:     return "panic";
    case ESP_RST_INT_WDT:   return "interrupt watchdog";
    case ESP_RST_TASK_WDT:  return "task watchdog";
    case ESP_RST_WDT:       return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT:  return "brown-out";
    default:                return "other";
    }
}

void applog_init(void)
{
    esp_reset_reason_t rr = esp_reset_reason();
    if (rr == ESP_RST_POWERON || s_rtc.magic != RING_MAGIC ||
        s_rtc.head >= APPLOG_RING_BYTES || s_rtc.wrapped > 1) {
        s_rtc.magic = RING_MAGIC; s_rtc.head = 0; s_rtc.wrapped = 0;
    }
    char mark[64];
    int n = snprintf(mark, sizeof(mark), "\n=== boot (%s) ===\n", reset_name(rr));
    if (n > 0) { ring_put(mark, n < (int)sizeof(mark) ? n : (int)sizeof(mark) - 1); }
    s_prev = esp_log_set_vprintf(applog_vprintf);
}

size_t applog_dump(char *buf, size_t buf_len)
{
    if (buf_len == 0) { return 0; }
    portENTER_CRITICAL(&s_mux);
    size_t avail = s_rtc.wrapped ? APPLOG_RING_BYTES : s_rtc.head;
    size_t want  = avail < buf_len - 1 ? avail : buf_len - 1;
    size_t start = (s_rtc.head + APPLOG_RING_BYTES - want) % APPLOG_RING_BYTES;
    for (size_t i = 0; i < want; i++) {
        char c = s_rtc.ring[(start + i) % APPLOG_RING_BYTES];
        buf[i] = (c == '\n' || c == '\t' || (c >= 0x20 && c < 0x7f)) ? c : '?';   // RTC memory can hold junk after a brown-out
    }
    buf[want] = '\0';
    portEXIT_CRITICAL(&s_mux);

    // Trim a leading partial line for cleanliness.
    char *nl = memchr(buf, '\n', want);
    if (nl && want == buf_len - 1) {
        size_t off = (size_t)(nl - buf) + 1;
        memmove(buf, buf + off, want - off + 1);
        return want - off;
    }
    return want;
}

void applog_note(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n > 0) {
        ESP_LOGW("note", "%s", line);
    }
}
