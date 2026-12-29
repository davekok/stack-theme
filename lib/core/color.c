/* Colour maths: hex parsing and formatting, sRGB <-> OKLab, luminance. */
#include "core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int st_color_parse_hash(const char *d, StVal *out)
{
    size_t n = strlen(d);
    int v[8];
    if (n != 3 && n != 4 && n != 6 && n != 8)
        return -1;
    for (size_t i = 0; i < n; i++)
        if ((v[i] = hexval(d[i])) < 0)
            return -1;
    double ch[4] = { 0, 0, 0, 1 };
    if (n <= 4) {
        for (size_t i = 0; i < n; i++)
            ch[i] = (v[i] * 17) / 255.0;
    } else {
        for (size_t i = 0; i < n / 2; i++)
            ch[i] = (v[2 * i] * 16 + v[2 * i + 1]) / 255.0;
    }
    out->type = ST_V_COLOR;
    out->r = ch[0];
    out->g = ch[1];
    out->b = ch[2];
    out->a = ch[3];
    out->n = 0;
    return 0;
}

static int byte(double x)
{
    if (x <= 0) return 0;
    if (x >= 1) return 255;
    return (int)lround(x * 255.0);
}

void st_color_format(const StVal *c, char *buf, size_t n)
{
    if (byte(c->a) == 255)
        snprintf(buf, n, "#%02x%02x%02x", byte(c->r), byte(c->g), byte(c->b));
    else
        snprintf(buf, n, "rgba(%d,%d,%d,%.3f)", byte(c->r), byte(c->g), byte(c->b),
                 byte(c->a) / 255.0);
}

void st_color_clip(StVal *c)
{
    double *ch[4] = { &c->r, &c->g, &c->b, &c->a };
    for (int i = 0; i < 4; i++) {
        if (!(*ch[i] >= 0)) *ch[i] = 0;   /* also NaN */
        if (*ch[i] > 1) *ch[i] = 1;
    }
}

static double lin(double c)
{
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double delin(double c)
{
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1 / 2.4) - 0.055;
}

void st_color_to_oklab(const StVal *c, double lab[3])
{
    double r = lin(c->r), g = lin(c->g), b = lin(c->b);
    double l = cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    double m = cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    double s = cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    lab[0] = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
    lab[1] = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
    lab[2] = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
}

void st_color_from_oklab(const double lab[3], double alpha, StVal *out)
{
    double l = lab[0] + 0.3963377774 * lab[1] + 0.2158037573 * lab[2];
    double m = lab[0] - 0.1055613458 * lab[1] - 0.0638541728 * lab[2];
    double s = lab[0] - 0.0894841775 * lab[1] - 1.2914855480 * lab[2];
    l = l * l * l;
    m = m * m * m;
    s = s * s * s;
    out->type = ST_V_COLOR;
    out->r = delin(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s);
    out->g = delin(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s);
    out->b = delin(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
    out->a = alpha;
    out->n = 0;
    st_color_clip(out);
}

double st_color_luminance(const StVal *c)
{
    return 0.2126 * lin(c->r) + 0.7152 * lin(c->g) + 0.0722 * lin(c->b);
}

double st_color_delta_e(const StVal *a, const StVal *b)
{
    double x[3], y[3];
    st_color_to_oklab(a, x);
    st_color_to_oklab(b, y);
    return sqrt((x[0] - y[0]) * (x[0] - y[0]) + (x[1] - y[1]) * (x[1] - y[1]) +
                (x[2] - y[2]) * (x[2] - y[2]));
}
