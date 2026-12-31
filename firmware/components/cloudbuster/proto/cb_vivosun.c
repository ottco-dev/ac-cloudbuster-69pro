#include "cb_vivosun.h"
#include <math.h>
#include <string.h>

bool cb_vivosun_match(const char *name) { return !strcmp(name, "ThermoBeacon2"); }

static int s16(const uint8_t *p) { return (int16_t)(p[0] | (p[1] << 8)); }

bool cb_vivosun_decode(const uint8_t *d, size_t n, cb_vivosun_t *out) {
    memset(out, 0, sizeof *out);
    if (n < 11 || d[0] != 0x0D) return false;
    for (int i = 0; i < 2; i++) {
        int a = s16(d + 1 + 6 * i), b = s16(d + 3 + 6 * i);
        if (a == -1 || b == -1) continue;                 /* kein Fuehler */
        double t = a / 16.0, h = b / 16.0;
        if (t < -40 || t > 85 || h < 0 || h > 100) continue;
        out->has[i] = true;
        out->temp[i] = (float)(rint(t * 10) / 10);
        out->rh[i] = (float)(rint(h * 10) / 10);
        if (i == 0) {
            double tr = rint(t * 10) / 10, hr = rint(h * 10) / 10;
            out->vpd = (float)(rint(0.61078 * exp(17.27 * tr / (tr + 237.3)) * (1 - hr / 100) * 100) / 100);
        }
    }
    out->valid = true;
    return true;
}
