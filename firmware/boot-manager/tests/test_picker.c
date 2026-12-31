// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exercise the real RLE renderer and selection logic with a memory GOP.
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define STATIC static
#define CONST const
#define TRUE 1
#define FALSE 0
#define IN
#define OUT
#define VOID void
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define AsciiStriCmp strcasecmp
typedef uint8_t UINT8;
typedef int8_t INT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef size_t UINTN;
typedef ptrdiff_t INTN;
typedef wchar_t CHAR16;
typedef int BOOLEAN;
typedef struct { UINT8 Blue, Green, Red, Reserved; } EFI_GRAPHICS_OUTPUT_BLT_PIXEL;
typedef EFI_GRAPHICS_OUTPUT_BLT_PIXEL Pixel;
typedef struct _GOP EFI_GRAPHICS_OUTPUT_PROTOCOL;
typedef struct _GOP {
    void (*Blt)(struct _GOP *, Pixel *, int, UINTN, UINTN, UINTN, UINTN, UINTN, UINTN, UINTN);
    UINTN width, height;
    Pixel *pixels;
} GOP;
enum { EfiBltVideoFill, EfiBltBufferToVideo, UniXNUUiGraphics, UniXNUThemePicker, UniXNUEntryAction,
       UniXNUActionReset, UniXNUActionShutdown, UniXNUActionFastboot, UniXNUActionTools, UniXNUActionExit };
enum { UniXNULayoutAuto, UniXNULayoutPortrait, UniXNULayoutLandscape };
typedef struct { const char *Id; const CHAR16 *Title; int Type, Action; } UNIXNU_ENTRY;
typedef struct {
    const CHAR16 *Title;
    char Error[120], Notice[120];
    UINTN EntryCount, Lang, Layout, FallbackTimeout;
    UNIXNU_ENTRY Entries[12];
} UNIXNU_CONFIG;
typedef struct {
    GOP *Gop;
    UINTN Width, Height, Mode, Theme, Portrait, VisibleRows;
    CHAR16 Notice[160];
} UNIXNU_UI;

static int StrCmp(const CHAR16 *a, const CHAR16 *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a - *b;
}
static void UnicodeSPrintAsciiFormat(CHAR16 *out, UINTN size, const char *fmt, const char *s)
{
    assert(!strcmp(fmt, "%a"));
    for (UINTN i = 0; i < size / 2; ++i) if (!(out[i] = (UINT8)s[i])) return;
    abort();
}
static void UnicodeSPrint(CHAR16 *out, UINTN size, const CHAR16 *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    UINTN i = 0;
    for (; *fmt; ++fmt) {
        assert(i + 1 < size / 2);
        if (*fmt != '%') { out[i++] = *fmt; continue; }
        ++fmt;
        if (*fmt == 's') {
            const CHAR16 *s = va_arg(ap, const CHAR16 *);
            while (*s) { assert(i + 1 < size / 2); out[i++] = *s++; }
        } else {
            assert(*fmt == 'u');
            char d[16];
            snprintf(d, sizeof(d), "%u", va_arg(ap, unsigned));
            for (UINTN j = 0; d[j]; ++j) { assert(i + 1 < size / 2); out[i++] = d[j]; }
        }
    }
    out[i] = 0;
    va_end(ap);
}

#include "../UiPicker.c"

static void blt(GOP *g, Pixel *p, int op, UINTN sx, UINTN sy, UINTN x, UINTN y, UINTN w, UINTN h, UINTN stride)
{
    assert(!sx && !sy && w && h && w <= g->width && h <= g->height && x <= g->width - w && y <= g->height - h);
    assert((op == EfiBltVideoFill && !stride) || (op == EfiBltBufferToVideo && stride == w * sizeof(*p)));
    for (UINTN row = 0; row < h; ++row) {
        Pixel *dest = g->pixels + (y + row) * g->width + x;
        if (op == EfiBltBufferToVideo) memcpy(dest, p + w * row, w * sizeof(*p));
        else for (UINTN i = 0; i < w; ++i) dest[i] = *p;
    }
}

static uint32_t band(GOP *g, UINTN y, UINTN h)
{
    uint32_t hash = 2166136261u;
    for (UINTN i = y * g->width; i < (y + h) * g->width; ++i)
        hash = (hash ^ g->pixels[i].Red) * 16777619u;
    return hash;
}

static void exercise(UINTN w, UINTN h)
{
    GOP g = {blt, w, h, calloc(w * h, sizeof(Pixel))};
    assert(g.pixels);
    UNIXNU_UI ui = {.Gop=&g,.Width=w,.Height=h,.Mode=UniXNUUiGraphics,.Theme=UniXNUThemePicker,.Portrait=w < h};
    UNIXNU_CONFIG cfg = {.Title=L"OPPO Pad Mini",.EntryCount=3,.FallbackTimeout=30,.Entries={
        {"macos",L"macOS",0,0}, {"reset",L"Restart",UniXNUEntryAction,UniXNUActionReset},
        {"shutdown",L"Power off",UniXNUEntryAction,UniXNUActionShutdown}
    }};
    UniXNUUiPickerInit(&cfg,&ui);
    assert(UniXNUUiPickerIsActive(&ui) && ui.VisibleRows == 4);
    UniXNUUiPickerDrawFrame(&ui,&cfg);
    for (UINTN i=0; i<mLay.count; ++i) {
        UniXNUUiPickerDrawEntry(&ui,&cfg,i,i==0);
        struct picker_slot s = mLay.slots[i];
        assert(UniXNUUiPickerHitTest(s.x+s.w/2,s.y+s.h/2) == (INTN)i);
    }
    struct picker_slot os = mLay.slots[0];
    uint32_t selected = band(&g,os.y,os.h);
    UniXNUUiPickerDrawEntry(&ui,&cfg,0,FALSE);
    assert(selected != band(&g,os.y,os.h));
    UniXNUUiPickerDrawEntry(&ui,&cfg,0,TRUE);
    assert(selected == band(&g,os.y,os.h));
    for (UINTN lang=0; lang<2; ++lang) {
        assert(mLang == lang);
        for (unsigned mode=0; mode<3; ++mode) {
            UINTN key = !mode ? PICKER_STR_HINT_NO_INPUT : mode == 1 ? PICKER_STR_HINT_KEYS : PICKER_STR_HINT_TIMER;
            uint32_t expected;
            DrawBand(&g,mLay.hint_y,gPickerStr[lang][key],mPal[C_MUTED]);
            expected = band(&g,mLay.hint_y,PICKER_BAND_H);
            DrawBand(&g,mLay.hint_y,NULL,mPal[C_MUTED]);
            assert(expected != band(&g,mLay.hint_y,PICKER_BAND_H));
            for (unsigned recovery=0; recovery<2; ++recovery) {
                UniXNUUiPickerDrawCountdown(&ui,&cfg,0,recovery,mode>0,mode==2,5000);
                assert(band(&g,mLay.hint_y,PICKER_BAND_H) == expected);
            }
        }
        UniXNUUiPickerDrawCountdown(&ui,&cfg,0,FALSE,TRUE,FALSE,-1);
        UniXNUUiPickerToggleLang(&ui,&cfg,0);
    }
    if (h > w) {
        cfg.Entries[3] = (UNIXNU_ENTRY){BOOT_INSTALLER_ENTRY,L"Install",0,0};
        cfg.EntryCount = 4;
        UniXNUUiPickerInit(&cfg,&ui);
        assert(UniXNUUiPickerIsActive(&ui));
        UniXNUUiPickerDrawFrame(&ui,&cfg);
        for (UINTN i=0; i<mLay.count; ++i) UniXNUUiPickerDrawEntry(&ui,&cfg,i,i==3);
        struct picker_slot s = mLay.slots[3];
        uint32_t en = band(&g,s.y,s.h);
        UniXNUUiPickerToggleLang(&ui,&cfg,3);
        assert(band(&g,s.y,s.h) != en);
        UniXNUUiPickerToggleLang(&ui,&cfg,3);
        assert(band(&g,s.y,s.h) == en);
        cfg.EntryCount = 6;
        cfg.Entries[4] = (UNIXNU_ENTRY){"one",L"One",0,0};
        cfg.Entries[5] = (UNIXNU_ENTRY){"two",L"Two",0,0};
        for (cfg.Lang=0; cfg.Lang<2; ++cfg.Lang) {
            UniXNUUiPickerInit(&cfg,&ui);
            assert(!UniXNUUiPickerIsActive(&ui));
        }
        cfg.Entries[3] = (UNIXNU_ENTRY){"glyph",L"WWWWWWWWDf",0,0};
        assert(TextWidth(cfg.Entries[3].Title) == 356);
        UniXNUUiPickerInit(&cfg,&ui);
        assert(!UniXNUUiPickerIsActive(&ui)); // advance fits at 1680, ink does not
        cfg.Entries[3].Title=L"Short";
        UniXNUUiPickerInit(&cfg,&ui);
        assert(UniXNUUiPickerIsActive(&ui));
    }
    cfg.EntryCount=3;
    cfg.Layout = h > w ? UniXNULayoutLandscape : UniXNULayoutPortrait;
    UniXNUUiPickerInit(&cfg,&ui);
    assert(!UniXNUUiPickerIsActive(&ui));
    cfg.Layout=UniXNULayoutAuto;
    cfg.Entries[1].Action=UniXNUActionTools;
    UniXNUUiPickerInit(&cfg,&ui);
    assert(!UniXNUUiPickerIsActive(&ui));
    cfg.Entries[1].Action=UniXNUActionReset;
    ui.Gop=NULL;
    UniXNUUiPickerInit(&cfg,&ui);
    assert(!UniXNUUiPickerIsActive(&ui));
    free(g.pixels);
}

int main(void)
{
    exercise(1680,2520);
    exercise(1600,1700);
    exercise(1600,900);
    exercise(3392,2400);
    puts("picker GOP, language, timer, input and fallback passed");
    return 0;
}
