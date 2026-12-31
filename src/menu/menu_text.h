#pragma once
// Measures and shortens text so that it fits the game's menu.
//
// A row of the front end is one line in a field of a fixed width. Wider text is cut off, or runs under the value next
// to it. The widths below are the movie's own, each a little reduced, in pixels of its stage of 1280 x 720. Letters are
// 14 px high, those of the title 18 px. The letters' widths come from the menu's font (menu_font.h). A test checks
// every text of the menu.
#include <windows.h>
#include <cstring>
#include "menu/menu_font.h"

#define MT_ROW 304 // a row's own text, on the left
#define MT_VALUE 160 // the value next to it
#define MT_OPTION 238 // an option between its two arrows
#define MT_DESC 630 // the line under the menu, about the row the cursor is on
#define MT_TITLE 288 // the page's title
#define MT_TITLE_PX 18
#define MT_LINE 160 // the size of a buffer for one row's text, in bytes
#define MT_DOTS "\xE2\x80\xA6"

static int MtNext(const char*& p) // the next character of a UTF-8 text; p moves past it
{
    const unsigned char c = (unsigned char)*p++;
    int n = c >= 0xF0   ? 3
            : c >= 0xE0 ? 2
            : c >= 0xC0 ? 1
                        : 0,
        v = n == 3   ? c & 7
            : n == 2 ? c & 15
            : n == 1 ? c & 31
                     : c;
    while (n-- > 0 && (*p & 0xC0) == 0x80) v = v << 6 | (*p++ & 0x3F);
    return v;
}
static int MtFind(int c) // a character's index in kMenuFont, or -1 if the menu's font doesn't have it
{
    int lo = 0, hi = (int)_countof(kMenuFont) - 1;
    while (lo <= hi)
    {
        const int m = (lo + hi) / 2;
        if (kMenuFont[m][0] == c) return m;
        if (kMenuFont[m][0] < c)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return -1;
}
static int MtAdvance(int c)
{
    const int k = MtFind(c);
    return k >= 0 ? kMenuFont[k][1] : c >= 0x1100 ? MENU_FONT_EM : 700;
} // a character that the font doesn't have gets a generous guess
static float MtWidth(const char* t, const char* end = nullptr, int px = 14)
{
    int w = 0;
    while (*t && (!end || t < end)) w += MtAdvance(MtNext(t));
    return (float)w * (float)px / (float)MENU_FONT_EM;
}
// Cuts a text that is too wide at a whole character and ends it with "...". Returns true if it was too wide.
static bool MtFit(char* t, size_t cap, float room, int px = 14)
{
    if (MtWidth(t, nullptr, px) <= room) return false;
    const char* p = t;
    int w = MtAdvance(0x2026);
    for (;;)
    {
        const char* q = p;
        if (!*q) break;
        w += MtAdvance(MtNext(q));
        if ((float)w * (float)px / (float)MENU_FONT_EM > room) break;
        p = q;
    }
    char* cut = t + (p - t);
    while (cut > t && (size_t)(cut - t) + sizeof(MT_DOTS) > cap) do
            cut--;
        while (cut > t && (*cut & 0xC0) == 0x80);
    while (cut > t && cut[-1] == ' ') cut--;
    if ((size_t)(cut - t) + sizeof(MT_DOTS) <= cap)
        memcpy(cut, MT_DOTS, sizeof(MT_DOTS));
    else
        *cut = 0;
    return true;
}
// Wraps a longer text over at most `max` rows and returns how many it took.
static int MtWrap(const char* t, float room, char (*out)[MT_LINE], int max)
{
    int n = 0;
    while (*t == ' ') t++;
    while (*t && n < max)
    {
        const char *end = nullptr, *p = t;
        if (n == max - 1)
            end = t + strlen(t); // the last row: all the rest, which MtFit shortens
        else
        {
            while (*p)
            {
                while (*p && *p != ' ') p++;
                if (MtWidth(t, p) > room) break;
                end = p;
                while (*p == ' ') p++;
            }
            if (!end)
            {
                end = t;
                for (const char* q = t; *q;)
                {
                    MtNext(q);
                    if (MtWidth(t, q) > room && end > t) break;
                    end = q;
                }
            } // a single word wider than a row: as much of it as fits
        }
        size_t len = (size_t)(end - t);
        if (len > MT_LINE - 1)
        {
            len = MT_LINE - 1;
            while (len && (t[len] & 0xC0) == 0x80) len--;
        }
        memcpy(out[n], t, len);
        out[n][len] = 0;
        MtFit(out[n], MT_LINE, room);
        n++;
        t = end;
        while (*t == ' ') t++;
    }
    return n;
}
