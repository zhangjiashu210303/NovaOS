#include "icons.h"
#include "icons_data.h"
#include "gpu.h"

void IconDraw(int id, int x, int y, int size)
{
    if (id < 0 || id >= ICON_COUNT)
        return;
    const IconBitmap& bmp = k_icons[id];
    GpuDrawIcon(x, y, size, bmp.px, bmp.w, bmp.h);
}
