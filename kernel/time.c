#include <kernel/time.h>
#include <arch/x86/io.h>
#include <stdint.h>

typedef struct {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t min;
    uint8_t sec;
} rtc_datetime_t;

// --- Değişkenler ---
volatile uint32_t g_ticks_ms = 0;
uint64_t g_boot_epoch = 0;
static uint32_t g_boot_ticks_ms = 0;
int g_hour = 0, g_minute = 0, g_second = 0;
volatile int test_counter = 0;
static int32_t g_tz_off_sec = 0;

extern void* getDriverFunction(const char* driver_name, const char* function_name);
typedef int (*rtc_control_fn_t)(const char* command, void* arg, uint32_t arg_size);

void time_set_tz_offset_sec(int32_t off_sec) { g_tz_off_sec = off_sec; }
int32_t time_get_tz_offset_sec(void) { return g_tz_off_sec; }

// --- Yardımcı Zaman Fonksiyonları ---

static int is_leap(int y) {
    return (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}

static int days_in_month(int y, int m) {
    static const int dm[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m == 2 && is_leap(y)) return 29;
    return dm[m-1];
}

static uint64_t days_since_epoch(int y, int m, int d) {
    uint64_t days = 0;
    for (int yr = 1970; yr < y; yr++) {
        days += is_leap(yr) ? 366 : 365;
    }
    for (int mo = 1; mo < m; mo++) {
        days += (uint64_t)days_in_month(y, mo);
    }
    days += (uint64_t)(d - 1);
    return days;
}

static uint64_t datetime_to_epoch(const rtc_datetime_t* t) {
    uint64_t days = days_since_epoch((int)t->year, (int)t->month, (int)t->day);
    uint64_t sec  = days * 86400ULL;
    sec += (uint64_t)t->hour * 3600ULL;
    sec += (uint64_t)t->min  * 60ULL;
    sec += (uint64_t)t->sec;
    return sec;
}

static rtc_datetime_t epoch_to_datetime(uint64_t epoch) {
    rtc_datetime_t out;
    uint64_t days = epoch / 86400ULL;
    uint64_t sod  = epoch % 86400ULL;

    out.hour = (uint8_t)(sod / 3600ULL);
    sod %= 3600ULL;
    out.min  = (uint8_t)(sod / 60ULL);
    out.sec  = (uint8_t)(sod % 60ULL);

    int y = 1970;
    while (1) {
        uint64_t yd = (uint64_t)(is_leap(y) ? 366 : 365);
        if (days >= yd) { days -= yd; y++; }
        else break;
    }

    int m = 1;
    while (1) {
        int md = days_in_month(y, m);
        if (days >= (uint64_t)md) { days -= (uint64_t)md; m++; }
        else break;
    }

    out.year  = (uint16_t)y;
    out.month = (uint8_t)m;
    out.day   = (uint8_t)(days + 1);

    return out;
}

static int parse_2digits(const char* s) {
    return (s[0] - '0') * 10 + (s[1] - '0');
}

static int parse_4digits(const char* s) {
    return (s[0] - '0') * 1000 +
           (s[1] - '0') * 100  +
           (s[2] - '0') * 10   +
           (s[3] - '0');
}

static int is_digit_char(char c) {
    return (c >= '0' && c <= '9');
}

static int parse_formatted_dt(const char* s, rtc_datetime_t* out) {
    /* Beklenen format: "DD-MM-YYYY HH:MM:SS" */
    if (!s || !out) return 0;

    int idx[12] = {0, 1, 3, 4, 6, 7, 8, 9, 11, 12, 14, 15};
    for (int i = 0; i < 12; i++) {
        if (!is_digit_char(s[idx[i]])) return 0;
    }
    if (!is_digit_char(s[17]) || !is_digit_char(s[18])) return 0;

    out->day   = (uint8_t)parse_2digits(s + 0);
    out->month = (uint8_t)parse_2digits(s + 3);
    out->year  = (uint16_t)parse_4digits(s + 6);
    out->hour  = (uint8_t)parse_2digits(s + 11);
    out->min   = (uint8_t)parse_2digits(s + 14);
    out->sec   = (uint8_t)parse_2digits(s + 17);
    return 1;
}

static void apply_datetime_to_clock(const rtc_datetime_t* t) {
    if (!t) return;
    g_boot_epoch = datetime_to_epoch(t);
    g_hour = (int)t->hour;
    g_minute = (int)t->min;
    g_second = (int)t->sec;
    g_boot_ticks_ms = g_ticks_ms;
}

// --- Ana Fonksiyonlar ---

void timer_init(uint32_t freq) {
    uint32_t divisor = 1193182 / freq;
    outb(0x43, 0x36);
    outb(0x40, (uint8_t)(divisor & 0xFF));
    outb(0x40, (uint8_t)((divisor >> 8) & 0xFF));
}

void timer_handler(void) {
    g_ticks_ms++;
    if (g_ticks_ms % 1000 == 0) {
        test_counter++;
        g_second++;
        if (g_second >= 60) {
            g_second = 0;
            g_minute++;
            if (g_minute >= 60) {
                g_minute = 0;
                g_hour++;
                if (g_hour >= 24) g_hour = 0;
            }
        }
    }
    outb(0x20, 0x20);
}

void time_init_from_rtc(void) {
    g_boot_ticks_ms = g_ticks_ms;

    rtc_control_fn_t ctrl = (rtc_control_fn_t)(uintptr_t)getDriverFunction("rtc", "control");
    if (!ctrl) return;

    char buf[24];
    int rc = ctrl("formatedTime_DD_MM_YYYY_HH_MM_SS", buf, sizeof(buf));
    if (rc >= 19) {
        buf[19] = '\0';
        rtc_datetime_t t;
        if (parse_formatted_dt(buf, &t)) {
            apply_datetime_to_clock(&t);
        }
    }
}

void time_init_from_rtc_str(const char* formatted_dt) {
    rtc_datetime_t t;
    if (parse_formatted_dt(formatted_dt, &t)) {
        apply_datetime_to_clock(&t);
    }
}

uint64_t time_now_epoch_sec(void) {
    uint32_t dt_ms = g_ticks_ms - g_boot_ticks_ms;
    return g_boot_epoch + (uint64_t)(dt_ms / 1000U);
}

rtc_datetime_t time_now_datetime(void) {
    return epoch_to_datetime(time_now_epoch_sec());
}

rtc_datetime_t time_now_datetime_local(void) {
    int64_t e = (int64_t)time_now_epoch_sec() + (int64_t)g_tz_off_sec;
    if (e < 0) e = 0;
    return epoch_to_datetime((uint64_t)e);
}

void time_format_hhmm(char* out6) {
    if (!out6) return;
    rtc_datetime_t t = time_now_datetime_local();
    out6[0] = (char)('0' + (t.hour / 10));
    out6[1] = (char)('0' + (t.hour % 10));
    out6[2] = ':';
    out6[3] = (char)('0' + (t.min / 10));
    out6[4] = (char)('0' + (t.min % 10));
    out6[5] = 0;
}

void time_format_hhmmss(char* out9) {
    if (!out9) return;
    rtc_datetime_t t = time_now_datetime_local();
    out9[0] = (char)('0' + (t.hour / 10));
    out9[1] = (char)('0' + (t.hour % 10));
    out9[2] = ':';
    out9[3] = (char)('0' + (t.min / 10));
    out9[4] = (char)('0' + (t.min % 10));
    out9[5] = ':';
    out9[6] = (char)('0' + (t.sec / 10));
    out9[7] = (char)('0' + (t.sec % 10));
    out9[8] = 0;
}