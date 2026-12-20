#ifndef PDN_JSON_H
#define PDN_JSON_H

#include <stdio.h>

static inline int pdn_utf8_width(const unsigned char *p)
{
    int width = *p >= 0xc2 && *p <= 0xdf ? 2 : *p >= 0xe0 && *p <= 0xef ? 3 :
                *p >= 0xf0 && *p <= 0xf4 ? 4 : 0;
    for (int i = 1; i < width; i++) if (!p[i] || (p[i] & 0xc0) != 0x80) return 0;
    if ((width == 3 && ((*p == 0xe0 && p[1] < 0xa0) || (*p == 0xed && p[1] >= 0xa0))) ||
        (width == 4 && ((*p == 0xf0 && p[1] < 0x90) || (*p == 0xf4 && p[1] >= 0x90)))) return 0;
    return width;
}

static inline void pdn_json_string(FILE *stream, const char *value)
{
    if (!value) { fputs("null", stream); return; }
    const unsigned char *p = (const unsigned char *)value;
    fputc('"', stream);
    for (; *p; p++) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', stream);
            fputc(*p, stream);
        } else if (*p < 32) fprintf(stream, "\\u%04x", *p);
        else if (*p < 128) fputc(*p, stream);
        else {
            int width = pdn_utf8_width(p);
            if (!width) fputs("\\ufffd", stream);
            else { fwrite(p, 1, width, stream); p += width - 1; }
        }
    }
    fputc('"', stream);
}

#endif
