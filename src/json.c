/* Small bounded JSON reader. Every parser checks types before using a token. */
#include "json.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct { Json *doc; size_t pos, length; } Parser;
static void space(Parser *p) { while (p->pos < p->length && strchr(" \r\n\t", p->doc->text[p->pos])) p->pos++; }
static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int value(Parser *p, int depth) {
    Json *d = p->doc; int index, child, count = 0; char c;
    space(p);
    if (depth > 48 || p->pos >= p->length || d->count >= d->capacity) return -1;
    index = d->count++; d->tokens[index].start = (int)p->pos;
    c = d->text[p->pos++];
    if (c == '{' || c == '[') {
        int object = c == '{'; char end = object ? '}' : ']';
        d->tokens[index].type = object ? J_OBJECT : J_ARRAY;
        space(p);
        if (p->pos < p->length && d->text[p->pos] != end) {
            for (;;) {
                if (object) {
                    child = value(p, depth + 1);
                    if (child < 0 || d->tokens[child].type != J_STRING) return -1;
                    space(p); if (p->pos >= p->length || d->text[p->pos++] != ':') return -1;
                }
                if (value(p, depth + 1) < 0) return -1;
                count++; space(p);
                if (p->pos >= p->length) return -1;
                if (d->text[p->pos] == end) break;
                if (d->text[p->pos++] != ',') return -1;
            }
        }
        if (p->pos >= p->length || d->text[p->pos++] != end) return -1;
    } else if (c == '"') {
        int ended = 0;
        d->tokens[index].type = J_STRING; d->tokens[index].start++;
        while (p->pos < p->length) {
            c = d->text[p->pos++];
            if ((unsigned char)c < 32) return -1;
            if (c == '"') { ended = 1; break; }
            if (c == '\\') {
                if (p->pos >= p->length) return -1;
                c = d->text[p->pos++];
                if (c == 'u') {
                    int n; for (n = 0; n < 4; n++) if (p->pos >= p->length || hex(d->text[p->pos++]) < 0) return -1;
                } else if (!strchr("\"\\/bfnrt", c)) return -1;
            }
        }
        if (!ended) return -1;
    } else if (c == '-' || isdigit((unsigned char)c)) {
        size_t start = p->pos - 1;
        d->tokens[index].type = J_NUMBER; p->pos = start;
        if (d->text[p->pos] == '-') p->pos++;
        if (p->pos >= p->length || !isdigit((unsigned char)d->text[p->pos])) return -1;
        if (d->text[p->pos] == '0') p->pos++;
        else while (p->pos < p->length && isdigit((unsigned char)d->text[p->pos])) p->pos++;
        if (p->pos < p->length && d->text[p->pos] == '.') {
            p->pos++; if (p->pos >= p->length || !isdigit((unsigned char)d->text[p->pos])) return -1;
            while (p->pos < p->length && isdigit((unsigned char)d->text[p->pos])) p->pos++;
        }
        if (p->pos < p->length && strchr("eE", d->text[p->pos])) {
            p->pos++; if (p->pos < p->length && strchr("+-", d->text[p->pos])) p->pos++;
            if (p->pos >= p->length || !isdigit((unsigned char)d->text[p->pos])) return -1;
            while (p->pos < p->length && isdigit((unsigned char)d->text[p->pos])) p->pos++;
        }
    } else {
        const char *literal = c == 't' ? "true" : c == 'f' ? "false" : c == 'n' ? "null" : NULL;
        size_t len = literal ? strlen(literal) : 0;
        if (!literal || p->pos - 1 + len > p->length || memcmp(d->text + p->pos - 1, literal, len)) return -1;
        p->pos += len - 1; d->tokens[index].type = c == 'n' ? J_NULL : J_BOOL;
    }
    d->tokens[index].end = (int)p->pos - (d->tokens[index].type == J_STRING ? 1 : 0);
    d->tokens[index].next = d->count; d->tokens[index].count = count;
    return index;
}
int j_parse(Json *d, const char *text, size_t length) {
    Parser p; memset(d, 0, sizeof(*d));
    if (!text || length == 0 || length > 1024 * 1024) return 0;
    d->capacity = (int)(length / 2 + 2); if (d->capacity > 65536) d->capacity = 65536;
    d->tokens = calloc((size_t)d->capacity, sizeof(JToken)); if (!d->tokens) return 0;
    d->text = text; p.doc = d; p.pos = 0; p.length = length;
    if (value(&p, 0) != 0) { j_free(d); return 0; }
    space(&p); if (p.pos != length) { j_free(d); return 0; }
    return 1;
}
void j_free(Json *d) { free(d->tokens); memset(d, 0, sizeof(*d)); }
int j_equal(const Json *d, int t, const char *s) {
    size_t length;
    if (t < 0 || t >= d->count || d->tokens[t].type != J_STRING) return 0;
    length = (size_t)(d->tokens[t].end - d->tokens[t].start);
    if (length == strlen(s) && !memcmp(d->text + d->tokens[t].start, s, length)) return 1;
    if (memchr(d->text + d->tokens[t].start, '\\', length)) {
        char decoded[strlen(s) + 1];
        return j_string(d, t, decoded, sizeof(decoded)) && !strcmp(decoded, s);
    }
    return 0;
}
int j_get(const Json *d, int object, const char *key) {
    int i, n;
    if (object < 0 || object >= d->count || d->tokens[object].type != J_OBJECT) return -1;
    i = object + 1;
    for (n = 0; n < d->tokens[object].count; n++) {
        int val = i + 1;
        if (j_equal(d, i, key)) return val;
        i = d->tokens[val].next;
    }
    return -1;
}
int j_at(const Json *d, int array, int index) {
    int t, i;
    if (array < 0 || array >= d->count || d->tokens[array].type != J_ARRAY || index < 0 || index >= d->tokens[array].count) return -1;
    t = array + 1; for (i = 0; i < index; i++) t = d->tokens[t].next; return t;
}
int j_string(const Json *d, int t, char *out, size_t size) {
    size_t n = 0; int i;
    if (!size || t < 0 || t >= d->count || d->tokens[t].type != J_STRING) return 0;
    for (i = d->tokens[t].start; i < d->tokens[t].end; i++) {
        unsigned char c = (unsigned char)d->text[i];
        if (c == '\\') {
            c = (unsigned char)d->text[++i];
            if (c == 'u') {
                unsigned int cp = 0; int k;
                for (k = 0; k < 4; k++) cp = cp * 16 + (unsigned)hex(d->text[++i]);
                if (cp < 32 || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
                if (cp >= 0x800) { if (n + 3 >= size) return 0; out[n++] = (char)(0xE0 | cp >> 12); out[n++] = (char)(0x80 | ((cp >> 6) & 63)); c = (unsigned char)(0x80 | (cp & 63)); }
                else if (cp >= 0x80) { if (n + 2 >= size) return 0; out[n++] = (char)(0xC0 | cp >> 6); c = (unsigned char)(0x80 | (cp & 63)); }
                else c = (unsigned char)cp;
            } else if (c == 'n' || c == 'r' || c == 't' || c == 'b' || c == 'f') return 0;
        }
        if (n + 1 >= size) return 0;
        out[n++] = (char)c;
    }
    out[n] = 0; return 1;
}
int j_bool(const Json *d, int t, int *out) {
    if (t < 0 || t >= d->count || d->tokens[t].type != J_BOOL) return 0;
    *out = d->text[d->tokens[t].start] == 't';
    return 1;
}
int j_number(const Json *d, int t, double *out) {
    char buf[80], *end; int len;
    if (t < 0 || t >= d->count || (d->tokens[t].type != J_NUMBER && d->tokens[t].type != J_STRING)) return 0;
    len = d->tokens[t].end - d->tokens[t].start;
    if (len <= 0 || len >= (int)sizeof(buf)) return 0;
    memcpy(buf, d->text + d->tokens[t].start, (size_t)len); buf[len] = 0;
    errno = 0; *out = strtod(buf, &end);
    return !errno && *end == 0 && end != buf && isfinite(*out);
}
