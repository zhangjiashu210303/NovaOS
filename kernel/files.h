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
    FV_TRASH,
    FV_COUNT,
};

void FilesInit();
void FilesDraw(int x, int y, int w, int h, int mx, int my);
void FilesClick(int mx, int my);
void FilesOpen(int view);
int  FilesCurrentView();
