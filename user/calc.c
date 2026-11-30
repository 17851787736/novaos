/* NovaOS 1.0 calculator, the shell (sh) edition: a .jaj program.
 *
 *     exec /app/sh/CALC.JAJ 1+2*3
 *
 * Same grammar as the kernel's `calc` so both give identical answers; this one
 * lives on disk as an ordinary package payload, which is what apj installs. */
#include "jaj.h"

static const char* g_s;

static void skip(void) {
    while (*g_s == ' ' || *g_s == '\t') ++g_s;
}

static double sq(double v) {
    if (v < 0) return -1e300;
    double x = v > 1 ? v : 1;
    for (int i = 0; i < 60; ++i) x = 0.5 * (x + v / x);
    return x;
}

static double expr(void);

static double number(void) {
    double v = 0;
    skip();
    while (*g_s >= '0' && *g_s <= '9') { v = v * 10 + (*g_s - '0'); ++g_s; }
    if (*g_s == '.') {
        ++g_s;
        double s = 0.1;
        while (*g_s >= '0' && *g_s <= '9') { v += (*g_s - '0') * s; s *= 0.1; ++g_s; }
    }
    return v;
}

static double primary(void) {
    skip();
    if (*g_s == '(') {
        ++g_s;
        double v = expr();
        skip();
        if (*g_s == ')') ++g_s;
        return v;
    }
    if ((*g_s >= 'a' && *g_s <= 'z') || (*g_s >= 'A' && *g_s <= 'Z')) {
        char name[8];
        int n = 0;
        while (((*g_s >= 'a' && *g_s <= 'z') || (*g_s >= 'A' && *g_s <= 'Z')) && n < 7)
            name[n++] = *g_s++;
        name[n] = 0;
        skip();
        if (*g_s == '(') ++g_s;
        double v = expr();
        skip();
        if (*g_s == ')') ++g_s;
        if (name[0] == 's' && name[1] == 'q' && name[2] == 'r' && name[3] == 't') v = sq(v);
        else if (name[0] == 'a' && name[1] == 'b' && name[2] == 's') v = v < 0 ? -v : v;
        else v *= v;
        return v;
    }
    return number();
}

static double unary(void) {
    skip();
    if (*g_s == '-') { ++g_s; return -unary(); }
    if (*g_s == '+') { ++g_s; return unary(); }
    return primary();
}

static double power(void) {
    double b = unary();
    skip();
    if (*g_s == '^') {
        ++g_s;
        double e = power();
        int n = (int)e;
        double r = 1;
        for (int i = 0; i < n && i < 4096; ++i) r *= b;
        return n < 0 ? 1.0 / r : r;
    }
    return b;
}

static double term(void) {
    double v = power();
    for (;;) {
        skip();
        char op = *g_s;
        if (op != '*' && op != '/' && op != '%') return v;
        ++g_s;
        double r = power();
        if (op == '*') v *= r;
        else if (op == '/') v = (r == 0) ? 0 : v / r;
        else v = (double)((int)v % (int)r);
    }
}

static double expr(void) {
    double v = term();
    for (;;) {
        skip();
        char op = *g_s;
        if (op != '+' && op != '-') return v;
        ++g_s;
        double r = term();
        v = (op == '+') ? v + r : v - r;
    }
}

static void fmt(char* buf, double v) {
    int n = 0;
    if (v < 0) { buf[n++] = '-'; v = -v; }
    int ip = (int)v;
    double frac = v - (double)ip;
    char rev[12];
    int rn = 0;
    if (ip == 0) rev[rn++] = '0';
    while (ip > 0) { rev[rn++] = (char)('0' + ip % 10); ip /= 10; }
    while (rn) buf[n++] = rev[--rn];
    int fn = 0;
    char fb[8];
    for (int i = 0; i < 6; ++i) {
        frac *= 10;
        int d = (int)frac;
        if (d > 9) d = 9;
        fb[fn++] = (char)('0' + d);
        frac -= d;
    }
    while (fn > 0 && fb[fn - 1] == '0') --fn;
    if (fn > 0) {
        buf[n++] = '.';
        for (int i = 0; i < fn; ++i) buf[n++] = fb[i];
    }
    buf[n] = 0;
}

int _start(JajApi* api) {
    if (api->argc < 2) {
        api->puts("usage: calc <expression>   e.g. calc (1+2)*3^2\n");
        return 2;
    }
    char expression[64];
    int n = 0;
    for (int i = 1; i < api->argc && n < 40; ++i) {
        for (const char* p = api->argv[i]; *p && n < 40; ++p) expression[n++] = *p;
    }
    expression[n] = 0;
    g_s = expression;
    double v = expr();
    skip();
    if (*g_s) {
        api->puts("calc: syntax error near \"");
        api->puts(g_s);
        api->puts("\"\n");
        return 1;
    }
    char buf[32];
    fmt(buf, v);
    api->puts(expression);
    api->puts(" = ");
    api->puts(buf);
    api->puts("\n");
    return 0;
}
