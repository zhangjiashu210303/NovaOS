#pragma once

// Icons are authored as SVG in assets/icons.svg and rasterised to RGBA8888 by
// tools/genicons.py. Keep this enum in sync with the generated k_icons[] table.
enum IconId {
    ICON_BACK = 0,
    ICON_FORWARD,
    ICON_UP,
    ICON_REFRESH,
    ICON_SEARCH,
    ICON_PLUS,
    ICON_CUT,
    ICON_COPY,
    ICON_PASTE,
    ICON_DELETE,
    ICON_SORT,
    ICON_GRID,
    ICON_LIST,
    ICON_FOLDER,
    ICON_IMAGE,
    ICON_FILE,
    ICON_DRIVE,
    ICON_COMPUTER,
    ICON_DOWNLOAD,
    ICON_DOCUMENTS,
    ICON_PICTURES,
    ICON_MUSIC,
    ICON_VIDEO,
    ICON_RECYCLE,
    ICON_SETTINGS,
    ICON_WIFI,
    ICON_TERMINAL,
    ICON_BROWSER,
    ICON_INFO,
    ICON_SHARE,
    // Lume-style coloured dock glyphs
    ICON_DOCK_LAUNCHPAD,
    ICON_DOCK_FINDER,
    ICON_DOCK_EDGE,
    ICON_DOCK_CHROME,
    ICON_DOCK_WECHAT,
    ICON_DOCK_QQ,
    ICON_DOCK_MUSIC,
    ICON_DOCK_PHOTOS,
    ICON_COUNT,
};

// Draw a scaled, alpha-blended icon at (x, y).
void IconDraw(int id, int x, int y, int size);
