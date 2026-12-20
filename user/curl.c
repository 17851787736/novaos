/* curl - a tiny HTTP client for NovaOS, shipped as an apj package in /app/sh.
 *
 *   curl <url>              print the body
 *   curl -i <url>           print status line, headers and body
 *   curl -I <url>           print status line and headers only
 *   curl -o <path> <url>    save the body to a file
 *   curl -v <url>           add a line about the network before fetching
 *
 * Plain http:// only (no TLS yet), IPv4 only, one request per run.
 */
#include "jaj.h"

#define CURL_BUF 16384

static char g_buf[CURL_BUF];

static int same(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static void put_num(JajApi* api, int v) {
    char d[12];
    int n = 0;
    if (v < 0) { api->putc('-'); v = -v; }
    if (v == 0) d[n++] = '0';
    while (v > 0) { d[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) api->putc(d[--n]);
}

static void put_body(JajApi* api, const char* s, int n) {
    for (int i = 0; i < n; ++i) {
        if (s[i] == '\r') continue;
        api->putc(s[i]);
    }
    if (n > 0 && s[n - 1] != '\n') api->putc('\n');
}

static void usage(JajApi* api) {
    api->puts("usage: curl [-v] [-i|-I] [-o <path>] <http://url>\n");
}

int _start(JajApi* api) {
    const char* url = 0;
    const char* out = 0;
    int head_only = 0, with_head = 0, verbose = 0;

    for (int i = 1; i < api->argc; ++i) {
        const char* a = api->argv[i];
        if (same(a, "-o") && i + 1 < api->argc) out = api->argv[++i];
        else if (same(a, "-I")) head_only = 1;
        else if (same(a, "-i")) with_head = 1;
        else if (same(a, "-v")) verbose = 1;
        else url = a;
    }
    if (!url) { usage(api); return 1; }

    if (verbose) {
        api->puts("* net   : ");
        api->puts(api->net_info());
        api->putc('\n');
    }
    if (api->net_up() != 0) {
        api->puts("curl: network is not available (no card or no DHCP lease)\n");
        return 2;
    }

    int n;
    if (head_only || with_head) {
        n = api->http_head(url, g_buf, CURL_BUF);
        if (n == -2) { api->puts("curl: no network card\n"); return 3; }
        if (n == -3) { api->puts("curl: DHCP did not hand out a lease\n"); return 4; }
        if (n < 0) { api->puts("curl: request failed\n"); return 5; }
        if (verbose) {
            api->puts("* fetch : ");
            put_num(api, n);
            api->puts(" bytes of response\n");
        }
        if (head_only) {
            /* stop at the blank line that ends the header block */
            int i = 0;
            for (; i < n; ++i) {
                if (i + 3 < n && g_buf[i] == '\r' && g_buf[i + 1] == '\n' &&
                    g_buf[i + 2] == '\r' && g_buf[i + 3] == '\n') break;
                if (g_buf[i] != '\r') api->putc(g_buf[i]);
            }
            api->putc('\n');
            return 0;
        }
        put_body(api, g_buf, n);
        return 0;
    }

    n = api->http_get(url, g_buf, CURL_BUF);
    if (n == -2) { api->puts("curl: no network card\n"); return 3; }
    if (n == -3) { api->puts("curl: DHCP did not hand out a lease\n"); return 4; }
    if (n < 0) { api->puts("curl: request failed (DNS, ARP or non-200 status)\n"); return 5; }

    if (verbose) {
        api->puts("* fetch : ");
        put_num(api, n);
        api->puts(" bytes\n");
    }
    if (out) {
        if (api->file_write(out, g_buf, n) != 0) {
            api->puts("curl: cannot write ");
            api->puts(out);
            api->putc('\n');
            return 6;
        }
        api->puts("saved ");
        put_num(api, n);
        api->puts(" bytes to ");
        api->puts(out);
        api->putc('\n');
        return 0;
    }
    put_body(api, g_buf, n);
    return 0;
}
