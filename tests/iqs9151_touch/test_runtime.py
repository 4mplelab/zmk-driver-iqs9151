"""Compile the production runtime ATI and touch signal helpers against I2C and
clock stubs.

Run with: python3 tests/iqs9151_touch/test_runtime.py
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'drivers/input/iqs9151.c').read_text()


def function(name):
    return re.search(r'static [^\n]*\b' + name + r'\(.*?\n}', source, re.S).group()


functions = '\n\n'.join(function(name) for name in [
    'iqs9151_touch_peak_permille', 'iqs9151_forced_write', 'iqs9151_forced_read',
    'iqs9151_runtime_ati'])
registers = (ROOT / 'drivers/input/iqs9151_regs.h').read_text()
names = ['IQS9151_ADDR_SYSTEM_CONTROL', 'IQS9151_SYS_CTRL_TP_RE_ATI', 'IQS9151_ADDR_INFO_FLAGS',
         'IQS9151_INFO_TP_ATI_ERROR', 'IQS9151_ADDR_TRACKPAD_ATI_TARGET',
         'IQS9151_ADDR_TP_ATI_COMPENSATION', 'IQS9151_TP_ATI_COMPENSATION_MASK']
definitions = '\n'.join(re.search(r'^#define ' + name + r'\s+[^\n]+', registers, re.M).group()
                        for name in names)
harness = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define BIT(n) (1U << (n))
#define BIT_MASK(n) (BIT(n) - 1U)
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define K_MSEC(ms) (ms)
#define IQS9151_FORCED_RETRIES 50
#define IQS9151_FORCED_RETRY_MS 5
#define IQS9151_RUNTIME_ATI_TIMEOUT_MS 2000
#define IQS9151_ATI_POLL_INTERVAL_MS 10
#define IQS9151_TOUCH_CHANNELS_MAX 64
#define CHANNELS 40
enum { IQS9151_TOUCH_ATI_NONE, IQS9151_TOUCH_ATI_RUNNING, IQS9151_TOUCH_ATI_OK,
       IQS9151_TOUCH_ATI_ERROR, IQS9151_TOUCH_ATI_FAILED };
struct iqs9151_config { int unused; };

static int64_t now_ms;
static int64_t ati_done_ms;   /* System Control answers with TP Re-ATI clear after this */
static int nacks;             /* transfers that fail before the device answers */
static uint16_t sys_ctrl = 0x0040;
static uint16_t info_flags;
static uint16_t target_written;
static uint16_t compensation[CHANNELS];
static unsigned sys_ctrl_writes;

static int64_t k_uptime_get(void) { return now_ms; }
static void k_sleep(int ms) { now_ms += ms; }
static uint16_t sys_get_le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void sys_put_le16(uint16_t v, uint8_t *p) { p[0] = v & 0xFF; p[1] = v >> 8; }
static uint16_t iqs9151_touch_channel_count(const struct iqs9151_config *cfg) {
    (void)cfg;
    return CHANNELS;
}
static int iqs9151_i2c_write(const struct iqs9151_config *cfg, uint16_t reg, const uint8_t *buf,
                             size_t len) {
    (void)cfg;
    if (nacks > 0) {
        nacks--;
        return -EIO;
    }
    assert(len == 2);
    if (reg == IQS9151_ADDR_TRACKPAD_ATI_TARGET) {
        target_written = sys_get_le16(buf);
    } else if (reg == IQS9151_ADDR_SYSTEM_CONTROL) {
        uint16_t value = sys_get_le16(buf);
        assert(value & IQS9151_SYS_CTRL_TP_RE_ATI);
        assert((value & 0x0040) && "keeps the bits it read");
        sys_ctrl_writes++;
    } else {
        assert(0 && "unexpected register");
    }
    return 0;
}
static int iqs9151_i2c_read(const struct iqs9151_config *cfg, uint16_t reg, uint8_t *buf,
                            size_t len) {
    (void)cfg;
    if (nacks > 0) {
        nacks--;
        return -EIO;
    }
    if (reg == IQS9151_ADDR_SYSTEM_CONTROL) {
        if (sys_ctrl_writes > 0 && now_ms < ati_done_ms) {
            return -EIO; /* busy with the ATI */
        }
        sys_put_le16(sys_ctrl, buf);
    } else if (reg == IQS9151_ADDR_INFO_FLAGS) {
        sys_put_le16(info_flags, buf);
    } else if (reg == IQS9151_ADDR_TP_ATI_COMPENSATION) {
        assert(len == CHANNELS * 2);
        for (int i = 0; i < CHANNELS; i++) {
            sys_put_le16(compensation[i], &buf[i * 2]);
        }
    } else {
        assert(0 && "unexpected register");
    }
    return 0;
}

static void reset(int64_t done, int nack_count) {
    now_ms = 0;
    ati_done_ms = done;
    nacks = nack_count;
    info_flags = 0;
    target_written = 0;
    sys_ctrl_writes = 0;
    for (int i = 0; i < CHANNELS; i++) {
        compensation[i] = 0xFC00 | (100 + i); /* high bits are not compensation */
    }
}
'''
tests = r'''
int main(void) {
    const struct iqs9151_config cfg = {0};
    uint8_t state;
    uint16_t comp;

    /* Peak: the largest rise over the reference, per mille; falls are ignored. */
    {
        uint8_t counts[8], refs[8];
        sys_put_le16(400, &counts[0]); sys_put_le16(400, &refs[0]);
        sys_put_le16(500, &counts[2]); sys_put_le16(400, &refs[2]); /* +250 */
        sys_put_le16(300, &counts[4]); sys_put_le16(400, &refs[4]); /* falls */
        sys_put_le16(900, &counts[6]); sys_put_le16(0, &refs[6]);   /* no reference */
        assert(iqs9151_touch_peak_permille(counts, refs, 4) == 250);
        assert(iqs9151_touch_peak_permille(counts, refs, 1) == 0);
    }

    /* A new target, the device busy for 300 ms, then the result. */
    reset(300, 3);
    compensation[7] = 914;
    assert(iqs9151_runtime_ati(&cfg, 600, &state, &comp) == 0);
    assert(target_written == 600);
    assert(sys_ctrl_writes == 1);
    assert(state == IQS9151_TOUCH_ATI_OK);
    assert(comp == 914);
    assert(now_ms >= 300 && now_ms < 400);

    /* TP ATI Error is reported as an error, not a failure. */
    reset(50, 0);
    info_flags = IQS9151_INFO_TP_ATI_ERROR;
    compensation[0] = 1023;
    assert(iqs9151_runtime_ati(&cfg, 900, &state, &comp) == 0);
    assert(state == IQS9151_TOUCH_ATI_ERROR);
    assert(comp == 1023);

    /* The ATI never finishes. */
    reset(1000000, 0);
    assert(iqs9151_runtime_ati(&cfg, 600, &state, &comp) == -ETIMEDOUT);
    assert(state == IQS9151_TOUCH_ATI_FAILED);
    assert(now_ms >= IQS9151_RUNTIME_ATI_TIMEOUT_MS);

    /* The device never answers the first write. */
    reset(0, 1000);
    assert(iqs9151_runtime_ati(&cfg, 600, &state, &comp) == -EIO);
    assert(state == IQS9151_TOUCH_ATI_FAILED);
    assert(target_written == 0);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    c_file = Path(tmp) / 'test.c'
    exe = Path(tmp) / 'test'
    c_file.write_text(harness.replace('#define CHANNELS 40', definitions + '\n#define CHANNELS 40')
                      + '\n' + functions + '\n' + tests)
    subprocess.run(['cc', '-std=c11', '-Wall', '-Werror', '-o', str(exe), str(c_file)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS')
