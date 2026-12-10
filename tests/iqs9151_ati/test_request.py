"""Compile the production ATI request against an I2C capture stub.

Run with: python3 tests/iqs9151_ati/test_request.py
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'drivers/input/iqs9151.c').read_text()
function = re.search(r'static int iqs9151_run_ati\([^\n]+\).*?\n}', source, re.S).group()
registers = (ROOT / 'drivers/input/iqs9151_regs.h').read_text()
names = ['IQS9151_ADDR_SYSTEM_CONTROL', 'IQS9151_SYS_CTRL_ALP_RE_ATI',
         'IQS9151_SYS_CTRL_TP_RE_ATI']
definitions = '\n'.join(re.search(r'^#define ' + name + r'\s+[^\n]+', registers, re.M).group()
                        for name in names)
# Nonzero defaults also exercise preservation of low and high register bits.
harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#define BIT(n) (1U << (n))
#define SYSTEM_CONTROL_0 0x02
#define SYSTEM_CONTROL_1 0x08
struct iqs9151_config { int unused; };
static int result;
static unsigned calls;
static void sys_put_le16(uint16_t v, uint8_t *p) { p[0] = v; p[1] = v >> 8; }
static int iqs9151_i2c_write(const struct iqs9151_config *cfg, uint16_t addr,
                            const uint8_t *data, size_t len) {
    assert(cfg != NULL);
    assert(addr == 0x11BC && len == 2);
    assert(data[0] == 0x62 && data[1] == 0x08);
    calls++;
    return result;
}
'''
harness += definitions + '\n' + function + r'''
int main(void) {
    struct iqs9151_config cfg = {0};
    assert(iqs9151_run_ati(&cfg) == 0);
    result = -5;
    assert(iqs9151_run_ati(&cfg) == -5);
    assert(calls == 2);
}
'''
with tempfile.TemporaryDirectory() as directory:
    test = Path(directory) / 'test.c'
    binary = Path(directory) / 'test'
    test.write_text(harness)
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(test), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('PASS: ATI command address, byte order, preserved bits, and I2C error propagation')
