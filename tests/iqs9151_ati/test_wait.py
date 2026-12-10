"""Compile the production ATI wait against RDY, I2C, and clock stubs.

Run with: python3 tests/iqs9151_ati/test_wait.py
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'drivers/input/iqs9151.c').read_text()
function = re.search(r'static int iqs9151_wait_for_ati\([^\n]+\).*?\n}', source, re.S).group()
registers = (ROOT / 'drivers/input/iqs9151_regs.h').read_text()
names = ['IQS9151_ADDR_SYSTEM_CONTROL', 'IQS9151_SYS_CTRL_ALP_RE_ATI',
         'IQS9151_SYS_CTRL_TP_RE_ATI']
definitions = '\n'.join(re.search(r'^#define ' + name + r'\s+[^\n]+', registers, re.M).group()
                        for name in names)
harness = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#define BIT(n) (1U << (n))
#define K_MSEC(ms) (ms)
#define IQS9151_ATI_POLL_INTERVAL_MS 10
#define LOG_WRN(...) (warnings++)
#define LOG_ERR(...) ((void)0)
struct device { const void *config; };
struct iqs9151_config { int irq_gpio; };

static int64_t now_ms;
static int64_t ready_from_ms;  /* RDY becomes active at this time (-1: never) */
static int nacks;              /* reads that fail before the first success */
static const uint16_t *values; /* System Control returned by successive reads */
static unsigned reads;
static unsigned warnings;

static int64_t k_uptime_get(void) { return now_ms; }
static void k_sleep(int ms) { now_ms += ms; }
static int gpio_pin_get_dt(const int *pin) {
    (void)pin;
    return ready_from_ms >= 0 && now_ms >= ready_from_ms;
}
static uint16_t sys_get_le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static int iqs9151_i2c_read(const struct iqs9151_config *cfg, uint16_t addr,
                            uint8_t *buf, size_t len) {
    assert(cfg != NULL);
    assert(addr == 0x11BC && len == 2);
    assert(gpio_pin_get_dt(&cfg->irq_gpio)); /* never polled outside RDY */
    if (nacks > 0) {
        nacks--;
        return -EIO;
    }
    buf[0] = values[reads] & 0xFF;
    buf[1] = values[reads] >> 8;
    reads++;
    return 0;
}

static void reset(int64_t ready, int nack_count, const uint16_t *seq) {
    now_ms = 0;
    ready_from_ms = ready;
    nacks = nack_count;
    values = seq;
    reads = 0;
    warnings = 0;
}
'''
harness += definitions + '\n' + function + r'''
int main(void) {
    struct iqs9151_config cfg = {0};
    struct device dev = {.config = &cfg};

    /* RDY late and one NACK: keep polling; done once the trackpad ATI clears,
     * even while the ALP ATI is still running (warned, not fatal). */
    static const uint16_t tp_then_alp[] = {0x0060, 0x0040};
    reset(20, 1, tp_then_alp);
    assert(iqs9151_wait_for_ati(&dev, 5000) == 0);
    assert(reads == 2 && warnings == 1);

    /* Both ATIs already finished: no warning. */
    static const uint16_t done[] = {0x0000};
    reset(0, 0, done);
    assert(iqs9151_wait_for_ati(&dev, 5000) == 0);
    assert(reads == 1 && warnings == 0);

    /* RDY never active: no reads, then timeout. */
    reset(-1, 0, done);
    assert(iqs9151_wait_for_ati(&dev, 5000) == -EIO);
    assert(reads == 0 && now_ms >= 5000);

    /* Every read NACKs: retried until the timeout. */
    reset(0, 1000000, done);
    assert(iqs9151_wait_for_ati(&dev, 5000) == -EIO);
    assert(now_ms >= 5000);

    /* Trackpad ATI never finishes: timeout. */
    static const uint16_t stuck[600] = {[0 ... 599] = 0x0020};
    reset(0, 0, stuck);
    assert(iqs9151_wait_for_ati(&dev, 5000) == -EIO);
}
'''
with tempfile.TemporaryDirectory() as directory:
    test = Path(directory) / 'test.c'
    binary = Path(directory) / 'test'
    test.write_text(harness)
    subprocess.run(['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', str(test), '-o', str(binary)],
                   check=True)
    subprocess.run([str(binary)], check=True)
print('PASS: ATI wait skips reads outside RDY, retries NACKs, gates only on the trackpad ATI')
