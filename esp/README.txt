NovaOS — UEFI 原生操作系统发行包（ESP）
=====================================

内容
----
EFI/BOOT/BOOTX64.EFI    NovaOS 内核（PE32+ EFI 应用，直接由固件加载）
NOVAOS/*.NVP            应用程序包（NVP1 容器，内核 shell 用 `nvp run <名>` 启动）
NOVAOS/*.EXE            独立 PE32+ 程序（无 NVP 包装）
NOVAOS/*.PY, *.CMD      示例脚本

启动方式
--------
1) 把本目录内容复制到一张 FAT32 U 盘根目录（保持 EFI/ 与 NOVAOS/ 两级目录结构）。
2) 目标机 UEFI 关闭 Secure Boot，选择该 U 盘启动。
3) 也可用 QEMU 直接以目录作为 FAT 盘启动：
   qemu-system-x86_64 -bios OVMF_CODE_4M.fd -drive format=raw,file=fat:rw:. -m 2048

应用
----
WordCraft   文字处理（真实 storytold/wordcraft 源码交叉编译）
GridCraft   电子表格
DeckCraft   演示文稿
PdfCraft    PDF 阅读与编辑
PhotoCraft  图像编辑

构建日期 2026-12-13
