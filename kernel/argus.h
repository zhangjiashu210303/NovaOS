#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// Argus — NovaOS 的现代任务管理器窗口
//
// 名称取自希腊神话的百眼巨人 Argus Panoptes（全方位监控）。界面与信息结构
// 参考开源项目 Ray-lea/Argus（Windows 版任务管理器），但完全用 NovaOS 原生
// GPU 原语绘制，数据直接取自内核：任务表、堆、SMP 拓扑、磁盘与网络计数。
//
// 该模块作为窗口管理器里的一个内置窗口（WM_ARGUS）运行：shell 每帧调用
// ArgusDraw() 重绘，键盘/鼠标经 ArgusKey()/ArgusClick() 分发。
// ---------------------------------------------------------------------------

// 绘制整个客户区。x,y,w,h 为客户区矩形（屏幕坐标），mx,my 为鼠标位置。
void ArgusDraw(int x, int y, int w, int h, int mx, int my);

// 鼠标左键在客户区内点击（屏幕坐标）。kind 为窗口种类（应为 WM_ARGUS）。
void ArgusClick(int kind, int mx, int my);

// 可打印字符 / 控制字符（由 shell 的键盘分发转来）。
void ArgusKey(int c);

// 导航键：1=左 2=右 3=上 4=下 5=Home 6=End 7=Del 8=PgUp 9=PgDn。
void ArgusSpecial(int special);

// 重置界面状态（例如每次新打开窗口时）。
void ArgusReset();
