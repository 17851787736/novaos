/* 1.0: the calculator engine.  Freestanding, no libm, no float formatting
 * from libc - the result formatter is written by hand. */
#include "calc.hpp"
#include "kstd.hpp"

namespace nova {
namespace {

const char* kErrSyntax = "syntax error";
const char* kErrDivZero = "division by zero";
const char* kErrDomain = "domain error";
const char* kErrName = "unknown function";

struct Parser {
    const char* s;
    const char* err;
};

void skip(Parser& p) {
    while (*p.s == ' ' || *p.s == '\t') ++p.s;
}

bool at_end(Parser& p) {
    skip(p);
    return *p.s == 0;
}

double sqrt_newton(double v) {
    if (v < 0) return -1e308;
    if (v == 0) return 0;
    double x = v > 1.0 ? v : 1.0;
    for (int i = 0; i < 60; ++i) x = 0.5 * (x + v / x);
    return x;
}

bool is_name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool is_name_char(char c) {
    return is_name_start(c) || (c >= '0' && c <= '9') || c == '_';
}

double parse_expr(Parser& p);

double parse_number(Parser& p) {
    skip(p);
    const char* start = p.s;
    double v = 0;
    while (*p.s >= '0' && *p.s <= '9') { v = v * 10.0 + (double)(*p.s - '0'); ++p.s; }
    if (*p.s == '.') {
        ++p.s;
        double scale = 0.1;
        while (*p.s >= '0' && *p.s <= '9') { v += (double)(*p.s - '0') * scale; scale *= 0.1; ++p.s; }
    }
    if (p.s == start) { p.err = kErrSyntax; return 0; }
    if (*p.s == 'e' || *p.s == 'E') {           /* 1e3 / 2.5e-2 */
        const char* save = p.s;
        ++p.s;
        bool neg = false;
        if (*p.s == '+' || *p.s == '-') { neg = (*p.s == '-'); ++p.s; }
        double exp = 0;
        const char* es = p.s;
        while (*p.s >= '0' && *p.s <= '9') { exp = exp * 10.0 + (double)(*p.s - '0'); ++p.s; }
        if (p.s == es) { p.s = save; }         /* not an exponent after all */
        else {
            for (double i = 0; i < exp && i < 300; ++i) v = neg ? v / 10.0 : v * 10.0;
        }
    }
    return v;
}

double parse_primary(Parser& p) {
    skip(p);
    char c = *p.s;
    if (c == '(') {
        ++p.s;
        double v = parse_expr(p);
        if (p.err) return 0;
        skip(p);
        if (*p.s != ')') { p.err = kErrSyntax; return 0; }
        ++p.s;
        return v;
    }
    if (is_name_start(c)) {
        char name[12];
        int n = 0;
        while (is_name_char(*p.s) && n < 11) name[n++] = *p.s++;
        name[n] = 0;
        skip(p);
        if (*p.s != '(') { p.err = kErrName; return 0; }
        ++p.s;
        double v = parse_expr(p);
        if (p.err) return 0;
        skip(p);
        if (*p.s != ')') { p.err = kErrSyntax; return 0; }
        ++p.s;
        if (kstd::strcmp(name, "sqrt") == 0) {
            if (v < 0) { p.err = kErrDomain; return 0; }
            return sqrt_newton(v);
        }
        if (kstd::strcmp(name, "abs") == 0) return v < 0 ? -v : v;
        if (kstd::strcmp(name, "sqr") == 0) return v * v;
        p.err = kErrName;
        return 0;
    }
    return parse_number(p);
}

double parse_unary(Parser& p) {
    skip(p);
    if (*p.s == '+') { ++p.s; return parse_unary(p); }
    if (*p.s == '-') { ++p.s; return -parse_unary(p); }
    return parse_primary(p);
}

double parse_power(Parser& p) {
    double base = parse_unary(p);
    if (p.err) return 0;
    skip(p);
    if (*p.s == '^') {
        ++p.s;
        double e = parse_power(p);             /* right associative */
        if (p.err) return 0;
        double v = 1.0;
        bool neg = false;
        int times = (int)e;
        if (e != (double)times) {              /* non-integer exponent */
            if (base < 0) { p.err = kErrDomain; return 0; }
            /* x^e via exp(e*ln x), ln through the Newton-based log */
            double ln = 0;
            if (base == 0) return 0;
            double x = base;
            int k = 0;
            while (x > 2.0) { x *= 0.5; ++k; }
            while (x < 0.5) { x *= 2.0; --k; }
            double z = x - 1.0, term = z, sum = 0;
            for (int i = 1; i < 80; ++i) { sum += term / (double)i; term *= -z * 1.0; }
            ln = sum + (double)k * 0.6931471805599453;
            double y = e * ln;
            double r = 1.0, t = 1.0;
            for (int i = 1; i < 40; ++i) { t *= y / (double)i; r += t; }
            return r;
        }
        if (times < 0) { neg = true; times = -times; }
        if (times > 4096) times = 4096;
        for (int i = 0; i < times; ++i) v *= base;
        return neg ? 1.0 / v : v;
    }
    return base;
}

double parse_term(Parser& p) {
    double v = parse_power(p);
    for (;;) {
        if (p.err) return 0;
        skip(p);
        char op = *p.s;
        if (op != '*' && op != '/' && op != '%') return v;
        ++p.s;
        double rhs = parse_power(p);
        if (p.err) return 0;
        if (op == '*') v *= rhs;
        else if (op == '/') {
            if (rhs == 0) { p.err = kErrDivZero; return 0; }
            v /= rhs;
        } else {
            if (rhs == 0) { p.err = kErrDivZero; return 0; }
            int a = (int)v, b = (int)rhs;
            v = (double)(a % b);
        }
    }
}

double parse_expr(Parser& p) {
    double v = parse_term(p);
    for (;;) {
        if (p.err) return 0;
        skip(p);
        char op = *p.s;
        if (op != '+' && op != '-') return v;
        ++p.s;
        double rhs = parse_term(p);
        if (p.err) return 0;
        v = (op == '+') ? v + rhs : v - rhs;
    }
}

}  // namespace

bool calc_eval(const char* expr, double* out, char* err, int errlen) {
    if (!expr || !*expr) { if (err) kstd::copy(err, "empty expression", errlen); return false; }
    Parser p{expr, nullptr};
    double v = parse_expr(p);
    if (!p.err && !at_end(p)) p.err = "trailing garbage";
    if (p.err) {
        if (err) kstd::copy(err, p.err, errlen);
        return false;
    }
    *out = v;
    return true;
}

const char* calc_format(char* buf, int cap, double v) {
    if (v != v) { kstd::copy(buf, "nan", cap); return buf; }        /* NaN */
    if (v > 1e38) { kstd::copy(buf, "inf", cap); return buf; }
    if (v < -1e38) { kstd::copy(buf, "-inf", cap); return buf; }

    int n = 0;
    if (v < 0) { buf[n++] = '-'; v = -v; }

    /* Sci notation keeps a 7-digit display readable for huge results. */
    int exp = 0;
    while (v >= 1.0e9 && exp < 60) { v /= 10.0; ++exp; }
    while (v > 0 && v < 1.0e-4) { v *= 10.0; --exp; }

    int ip = (int)v;                 /* safe: v < 1e9 here */
    double frac = v - (double)ip;
    /* print the integer part without 64-bit helpers */
    char rev[16];
    int rn = 0;
    if (ip == 0) rev[rn++] = '0';
    while (ip > 0 && rn < 12) { rev[rn++] = (char)('0' + (ip % 10)); ip /= 10; }
    while (rn && n + 1 < cap) buf[n++] = rev[--rn];

    /* decide the decimals: integers keep none, everything else up to six */
    int digits = 6;
    if (frac < 1e-9) digits = 0;
    char fracbuf[8];
    int fn = 0;
    for (int i = 0; i < digits && fn < 6; ++i) {
        frac *= 10.0;
        int d = (int)frac;
        if (d > 9) d = 9;
        fracbuf[fn++] = (char)('0' + d);
        frac -= (double)d;
    }
    while (fn > 0 && fracbuf[fn - 1] == '0') --fn;     /* trim trailing zeros */
    if (fn > 0) {
        if (n + 1 < cap) buf[n++] = '.';
        for (int i = 0; i < fn && n + 1 < cap; ++i) buf[n++] = fracbuf[i];
    }
    if (exp != 0 && n + 2 < cap) {
        buf[n++] = 'e';
        if (exp > 0) { buf[n++] = '+'; }
        char ev[8];
        int en = 0;
        int e = exp < 0 ? -exp : exp;
        if (e == 0) ev[en++] = '0';
        while (e > 0) { ev[en++] = (char)('0' + (e % 10)); e /= 10; }
        buf[n++] = exp < 0 ? '-' : '+';
        while (en) buf[n++] = ev[--en];
    }
    buf[n] = 0;
    if (n == 0) { buf[0] = '0'; buf[1] = 0; }
    return buf;
}

}  // namespace nova
