/* HTML -> plain text, just enough for the 1.1 browser window.
 *
 * No layout engine and no JavaScript: tags that mean "new line" become one,
 * <li> gets a dash, tables get spaces, everything else is dropped, and the
 * handful of entities that show up in real pages are decoded.  Script and
 * style bodies are skipped entirely so a page does not dump code at you. */
#include "html.hpp"
#include "kstd.hpp"

namespace nova {

namespace {

bool starts_ci(const char* s, const char* word) {
    while (*word) {
        if (!*s) return false;
        char a = *s++;
        char b = *word++;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return false;
    }
    return true;
}

/* skips "<...>": returns the index just past '>' */
int skip_tag(const char* s, int i, int len) {
    int q = 0;                       /* inside a quoted attribute value */
    for (; i < len; ++i) {
        char c = s[i];
        if (q) { if (c == q) q = 0; continue; }
        if (c == '"' || c == '\'') { q = c; continue; }
        if (c == '>') return i + 1;
    }
    return len;
}

bool is_break_tag(const char* name, int n) {
    static const char* brk[] = {"br", "p", "div", "tr", "h1", "h2", "h3", "h4",
                                "h5", "h6", "ul", "ol", "table", "section",
                                "article", "header", "footer", "nav", "hr", "pre",
                                "blockquote", "form", "li", "title"};
    for (unsigned k = 0; k < sizeof(brk) / sizeof(brk[0]); ++k) {
        int i = 0;
        while (i < n && brk[k][i]) {
            char a = name[i], b = brk[k][i];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (a != b) break;
            ++i;
        }
        if (i == n && !brk[k][i]) return true;
    }
    return false;
}

void put(char* out, int max, int& n, char c) {
    if (n < max - 1) out[n++] = c;
}

/* One code point as UTF-8, so a decoded entity like &#9654; lands as a real
 * glyph instead of a stray byte. */
void put_cp(char* out, int max, int& n, uint32_t cp) {
    if (cp < 0x80) { put(out, max, n, (char)cp); return; }
    if (cp < 0x800) {
        put(out, max, n, (char)(0xC0 | (cp >> 6)));
        put(out, max, n, (char)(0x80 | (cp & 0x3F)));
        return;
    }
    if (cp < 0x10000) {
        put(out, max, n, (char)(0xE0 | (cp >> 12)));
        put(out, max, n, (char)(0x80 | ((cp >> 6) & 0x3F)));
        put(out, max, n, (char)(0x80 | (cp & 0x3F)));
        return;
    }
    put(out, max, n, (char)(0xF0 | (cp >> 18)));
    put(out, max, n, (char)(0x80 | ((cp >> 12) & 0x3F)));
    put(out, max, n, (char)(0x80 | ((cp >> 6) & 0x3F)));
    put(out, max, n, (char)(0x80 | (cp & 0x3F)));
}

}  // namespace

int html_to_text(const char* html, int len, char* out, int max) {
    int n = 0;
    int last_break = 2;              /* avoid leading blank lines */
    bool pending_space = false;
    for (int i = 0; i < len;) {
        char c = html[i];
        if (c == '<') {
            int j = i + 1;
            bool closing = (j < len && html[j] == '/');
            if (closing) ++j;
            int ns = j;
            while (j < len && html[j] != '>' && html[j] != ' ' && html[j] != '\t' &&
                   html[j] != '\n' && html[j] != '\r') ++j;
            int nl = j - ns;
            const char* name = html + ns;

            /* script/style bodies are code, not text */
            if (!closing && nl > 0 &&
                ((nl == 6 && starts_ci(name, "script")) || (nl == 5 && starts_ci(name, "style")))) {
                const char* close = nl == 6 ? "script" : "style";
                int k = skip_tag(html, i, len);
                while (k + 2 < len) {
                    /* the closing tag is "</script" / "</style" */
                    if (html[k] == '<' && html[k + 1] == '/' &&
                        starts_ci(html + k + 2, close)) break;
                    ++k;
                }
                i = skip_tag(html, k, len);
                continue;
            }
            if (nl > 0 && (nl == 2 && starts_ci(name, "td")) ) { pending_space = true; }
            else if (nl > 0 && (nl == 2 && starts_ci(name, "th"))) { pending_space = true; }
            else if (nl > 0 && is_break_tag(name, nl)) {
                if (pending_space && n > 0) { put(out, max, n, ' '); pending_space = false; }
                if (last_break < 2 && n > 0) put(out, max, n, '\n');
                else if (last_break >= 2 && n > 0) put(out, max, n, '\n');
                ++last_break;
                if (!closing && nl == 2 && starts_ci(name, "li")) {
                    put(out, max, n, '-');
                    put(out, max, n, ' ');
                    last_break = 0;
                }
            }
            i = skip_tag(html, i, len);
            /* after <p> or </p> a blank line reads better than one newline */
            if (nl == 1 && starts_ci(name, "p")) {
                if (last_break < 2) { put(out, max, n, '\n'); ++last_break; }
            }
            continue;
        }
        if (c == '&') {
            int j = i + 1;
            char ent[10];
            int e = 0;
            while (j < len && html[j] != ';' && e < 9 && html[j] != ' ') ent[e++] = html[j++];
            ent[e] = 0;
            if (j < len && html[j] == ';') {
                uint32_t cp = 0;
                if (kstd::strcmp(ent, "amp") == 0) cp = '&';
                else if (kstd::strcmp(ent, "lt") == 0) cp = '<';
                else if (kstd::strcmp(ent, "gt") == 0) cp = '>';
                else if (kstd::strcmp(ent, "quot") == 0) cp = '"';
                else if (kstd::strcmp(ent, "apos") == 0) cp = '\'';
                else if (kstd::strcmp(ent, "nbsp") == 0) cp = ' ';
                else if (kstd::strcmp(ent, "mdash") == 0) cp = 0x2014;
                else if (kstd::strcmp(ent, "ndash") == 0) cp = 0x2013;
                else if (kstd::strcmp(ent, "hellip") == 0) cp = 0x2026;
                else if (kstd::strcmp(ent, "middot") == 0) cp = 0x00B7;
                else if (kstd::strcmp(ent, "times") == 0) cp = 0x00D7;
                else if (kstd::strcmp(ent, "copy") == 0) cp = 0x00A9;
                else if (kstd::strcmp(ent, "reg") == 0) cp = 0x00AE;
                else if (kstd::strcmp(ent, "lsquo") == 0) cp = 0x2018;
                else if (kstd::strcmp(ent, "rsquo") == 0) cp = 0x2019;
                else if (kstd::strcmp(ent, "ldquo") == 0) cp = 0x201C;
                else if (kstd::strcmp(ent, "rdquo") == 0) cp = 0x201D;
                else if (ent[0] == '#') {
                    uint32_t v = 0;
                    int k = 1;
                    if (ent[1] == 'x' || ent[1] == 'X') {
                        for (k = 2; ent[k]; ++k) {
                            char h = ent[k];
                            uint32_t d = h >= '0' && h <= '9' ? (uint32_t)(h - '0')
                                       : h >= 'a' && h <= 'f' ? (uint32_t)(h - 'a' + 10)
                                       : h >= 'A' && h <= 'F' ? (uint32_t)(h - 'A' + 10) : 99;
                            if (d > 15) break;
                            v = v * 16 + d;
                        }
                    } else {
                        for (; ent[k] >= '0' && ent[k] <= '9'; ++k) v = v * 10 + (uint32_t)(ent[k] - '0');
                    }
                    if (v >= 32 && v < 0x10000) cp = v;
                }
                if (cp) {
                    if (pending_space) { put(out, max, n, ' '); pending_space = false; }
                    put_cp(out, max, n, cp);
                    last_break = 0;
                    i = j + 1;
                    continue;
                }
                /* unknown entity: keep it literally rather than dropping text */
            }
        }
        if (c == '\r') { ++i; continue; }
        if (c == '\n' || c == '\t') { pending_space = true; ++i; continue; }
        if (c == ' ') { pending_space = true; ++i; continue; }
        if (pending_space && n > 0 && last_break == 0) put(out, max, n, ' ');
        pending_space = false;
        put(out, max, n, c);
        last_break = 0;
        ++i;
    }
    out[n] = 0;
    return n;
}

}  // namespace nova
