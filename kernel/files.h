#pragma once

// Windows 11 Explorer-style file manager.  Content views are backed by the
// boot ESP and the NTFS volume rather than a hard-coded list.
enum FilesView {
    FV_COMPUTER = 0,
    FV_BOOT,
    FV_NTFS,
    FV_IMAGES,
    FV_DOCS,
    FV_MUSIC,
    FV_VIDEO,
    FV_DOWNLOADS,
    FV_RAM,             // writable in-memory drive
    FV_TRASH,
    FV_COUNT,
};

void FilesInit();
void FilesDraw(int x, int y, int w, int h, int mx, int my);
void FilesClick(int mx, int my);
void FilesOpen(int view);
int  FilesCurrentView();

// --- Explorer interactions -------------------------------------------------
// Right-click on an item or blank space opens a context menu.
void FilesRightClick(int mx, int my);
// True while a context menu or the properties dialog is on screen; the shell
// uses this to let Escape / outside clicks dismiss overlays first.
bool FilesOverlayActive();
void FilesDismissOverlay();
// Keyboard shortcuts while Explorer is frontmost (Delete, F2, Ctrl+C/V/X).
void FilesKey(int key, bool ctrl);
// Toggle between large-icon grid and details list.
void FilesToggleView();
// Status text for the selected item, used by the details pane.
const char* FilesSelectedName();
