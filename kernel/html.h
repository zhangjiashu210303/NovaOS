#pragma once

#include "types.h"

// A deliberately small HTML/CSS subset renderer for the local browser view.
// Supported tags: h1-h3, p, div, span, b/strong, i/em, a, ul/ol/li, br, hr.
// Supported inline CSS: color, background-color, font-size, font-weight.
enum HtmlBlockType { HB_TEXT = 0, HB_HEADING, HB_PARA, HB_LIST, HB_RULE };

struct HtmlBlock {
    int  type;
    char text[256];
    u32  color;
    u32  bg;
    int  scale;                         // 1 = normal, 2 = heading
    bool bold;
    int  indent;
};

int  HtmlParse(const char* html, HtmlBlock* out, int max);
void HtmlRender(const HtmlBlock* blocks, int count, int x, int y, int w, int h,
                int scroll, int lineH);
int  HtmlLineCount(const HtmlBlock* blocks, int count, int w);
u32  HtmlCssColor(const char* value, u32 fallback);
