# pre 分支修复记录

对应审查报告：`NovaOS-实现问题报告.md`（commit `55b053a`）。
本分支（`pre`）只放源码，不含 `BOOTX64.EFI`、`*.EXE`、`*.DLL`、`*.img`。

> **验证范围**：本轮的验证是在 Linux 上用 `tools/cross_build.sh`（clang++/lld-link/nasm）产出 `BOOTX64.EFI`，再用 QEMU + OVMF 真正启动、截图、读串口完成的；§7 的每一项都有实机输出。§1–§6 的早期条目仍按当时条件只做了静态验证。

---

## 1. 已修复

| 编号 | 问题 | 改动 | 做法 |
| --- | --- | --- | --- |
| P0-1 | `build.bat` 缺 `exfat.cpp`/`usb.cpp`/`wifi_crypto.cpp`，链接报 `LNK2019` | `build.bat`、`tools/check_sources.py`（新增） | 源列表与链接行补齐三个文件；新增校验脚本，检查两个构建脚本的源清单一致、链接行覆盖编译列表 |
| P0-2 | 任何程序出错即整机停机 | `kernel/pe.h`、`kernel/pe.cpp`、`kernel/idt.cpp` | PE 运行期间置 `g_peRunning`；异常处理器先调 `PeHandleFault()`，记录 `vector/rip/cr2`，`longjmp` 回 `PeRunFile` 的恢复点，打印 `crashed (...) ; terminated` 后回到 shell。工作线程上的 fault 会把该任务标记为 dead，避免反复重入同一条指令 |
| P0-3 | `RaiseException` 空实现，panic/throw 后继续跑 | `kernel/win32_proc.inc` | 改为走 `g_exitFn(code)` 结束程序；无钩子时进入 `thread_yield()` 死亡循环，不再"正常返回" |
| P0-4 | WiFi 扫描硬编码 5 个假 AP、连接只置 bool | `kernel/wifi.cpp`、`kernel/shell.cpp` | 删除假 AP 列表；`WifiScan()` 返回 0 并在串口说明"无适配器 / 无扫描驱动"；`WifiConnect()` 因无扫描结果而失败；面板显示 `No wireless adapter installed` / `scan driver not implemented` |
| P0-4 | 电池固定 70% | `kernel/shell.cpp` | 无 ACPI EC 时不画电量，改为空电池 + 一道横线 |
| P0-4 | `CreateWindowEx` / `VirtualProtect` 假成功且无人知晓 | `kernel/win32_lib.inc`、`kernel/win32_mem.inc` | 首次调用时各打印一次明确警告（行为保持兼容，避免直接把现有程序打崩） |
| P0-5 | `kfree` 是空函数，堆只增不减 | `kernel/heap.cpp`、`kernel/heap.h` | 重写为 first-fit + 地址有序双向链表 + 相邻块合并；块头 64 字节、记录 `span/lead/size`；支持 256/4096 对齐；拒绝 double free 与堆外指针；`operator delete` 真正回收 |
| P0-7 | `MAX_TASKS = 12`，槽位只增不减 | `kernel/tasking.cpp` | 提到 64，缓解长会话耗尽 |
| P1-3 | 堆地址不校验，落在 8 GiB 之外会 `#PF` | `kernel/main.cpp` | 改用 `AllocateMaxAddress`（上限 4 GiB-1），并对 `heapPhys + 192 MiB` 与 `PagingPhysLimit()` 做校验，不满足直接报错停机（而不是先崩在堆里） |
| P1-5 | 日期算出"1 月 32 日"，小时溢出不带进位 | `kernel/main.cpp` | 用 `days_from_civil` / `civil_from_days`（Howard Hinnant 算法）把启动时间转成 Unix 秒、加 uptime、再分解；跨月、闰年、跨年、负偏移都正确 |
| P1-19 | 空闲时每秒强制全屏重绘 | `kernel/shell.cpp` | 去掉 `now - g_lastDraw >= 100`，改为托盘时钟分钟变化（`TimerTicks()/6000`）才重绘；输入/动画/dirty 仍即时重绘 |
| P2-8 / §4 | README 多处与代码不符 | `README.md`、`kernel/sysmem.h`、`kernel/win32_mem.inc` | 64 MiB → 192 MiB；`multitasking` → 协作式；`MODES.TXT` 说明实际不写；`USB boot` 说明是 UEFI 文件服务预读；exFAT 说明已可读（MBR、仅根目录）；Python 说明当前不可运行 |
| P2-4 | 无自动测试 | `tools/tests/`（新增） | 主机侧单元测试：堆分配器（复用/合并/对齐/野指针/5000 次随机 churn/数据完整性）与日期算法；`tools/tests/run.sh` 一键运行 |

## 2. 行为变化（需要在 QEMU 里重点复测）

1. **程序崩溃不再停机**：`run` 一个会空指针/除零的程序，预期终端出现
   `run: 'X.EXE' crashed (page fault rip=... cr2=...); terminated`，随后 shell 仍可输入。
2. **Rust `panic!` / C++ `throw` 会直接结束程序**，退出码为异常码；不会再"继续执行然后随机崩"。
3. **`wifi scan` 返回 0 个网络**，`wifi connect` 报 `no scan results`；设置面板显示"无适配器/无扫描驱动"。这是有意为之，不再是演示数据。
4. **内存可回收**：反复 `ls`、`run` 小程序、开关窗口，`HeapUsed` 应回落而不是单调上涨。`run` 的 PE 映像本身仍未释放（见 §3）。
5. **日期正确**：把 RTC 设到 1 月 31 日 23:30，等一小时应显示 2 月 1 日 00:30。
6. **空闲不再每秒重绘**：桌面静止时 CPU 占用应明显下降；托盘时间每分钟更新一次。

## 3. 未修（及原因）

| 编号 | 项 | 原因 |
| --- | --- | --- |
| P0-2 剩余 | 内核自身 fault 仍 `cpu_halt` | 没有内核态恢复点；在没有可启动环境的情况下做"内核 panic 恢复"风险过高 |
| P0-5 剩余 | PE/DLL 映像退出不释放 | 程序返回后窗口回调仍指向映像代码；必须先让 `Wm` 支持按程序关闭窗口，否则释放即崩 |
| P0-6 | 无持久化 | 需要 FS 写接口 + RAM 盘到磁盘镜像的同步，属于新子系统 |
| P0-7 剩余 | 仍是协作式调度 | 抢占要把 `isr_common` 的中断帧与 `context_switch` 的 callee-saved 帧统一，属于调度器重构，必须边跑边调 |
| P0-8 | 无 AHCI / xHCI HID / HDA / DHCP | 四个独立驱动模块，无法在本环境验证 |
| P1-2/P1-4 | 固定 8 GiB 恒等映射、无 NX/W^X | PE 映像在堆上执行，启用 NX 前必须先有"代码页"映射；否则所有程序立刻 `#PF` |
| P1-6…P1-18 | NTFS 子目录/属性、CJK 字形、TLS、网络状态机、子模块 | 单项工作量都大于本轮全部改动；其中 `.gitmodules` 需要确认 fork 的上游 URL，贸然添加会让 `submodule update` 失败得更早 |
| P2-1 | 无 LICENSE | 授权方式需仓库作者决定，不能代为选择 |

## 4. 本轮验证

| 手段 | 结果 |
| --- | --- |
| `clang++ --target=x86_64-pc-windows-msvc -fms-extensions -std=c++20 -fsyntax-only` 跑全部 41 个 `kernel/*.cpp` | 0 错误 |
| 堆分配器单元测试（Linux + ASan，`tools/tests/run.sh`） | 通过：复用、相邻合并、4096 对齐、double free/野指针被忽略、2000 次分配释放循环不耗尽、5000 次随机 churn 数据完整、`HeapUsed` 归零 |
| 日期算法单元测试（`tools/tests/run.sh`） | 通过：`1/31 + 1h`、闰年 `2/28 + 2h`、跨年、负偏移 |
| `python3 tools/check_sources.py` | `ok: build scripts agree`（40 个 cpp；`log.cpp` 为未被任何脚本编译的孤儿文件，仅告警） |
| MSVC 实际编译 + `run-test.bat` 启动 | **未做**（本机无 Windows 工具链） |

建议的复测顺序：

```bat
build.bat
python tools\check_sources.py
run-test.bat
```

进入桌面后：`wifi scan`（应为 0）、`run HELLO.EXE`、再 `run` 一个故意除零的程序（应回到 shell）、反复 `ls` 观察 `sysinfo` 的堆占用。

## 5. 已知取舍

- `VirtualProtect` 仍返回成功，只是加了警告。改成失败会让大量 CRT 初始化路径直接拒绝启动，在没有运行验证的情况下不适合。
- `CreateWindowEx` 仍返回假句柄，只是加了警告。真正的修法是把它接到 `WmAppCreate`，但那需要把 Win32 消息泵映射到 NovaOS 的 `WM_APP` 回调，属于新子系统。
- 堆从 bump 改成 free list 后，**任何潜在的 use-after-free 都会从"静默"变成"可见"**。这是修 P0-5 必须承担的风险，也是复测时要重点观察的地方。

## 6. 真正的 IA-32e ring1 / ring2（本轮新增）

不再是 UI 标签或伪实现：内核现在用 `IRETQ` 真正进入 CPL1/CPL2 执行 payload，并通过 `INT 0x80`（DPL=3 的 64-bit interrupt gate）返回 ring0。新增 shell 命令 `ring`，四项实测全部 PASS。

### 6.1 新增/改动文件

| 文件 | 作用 |
| --- | --- |
| `kernel/ring.h` / `kernel/ring.cpp` | probe driver：`RingProbe` / `RingSyscall` / `RingHandleFault`；用 `pe_setjmp`/`pe_longjmp` 把外层环的 syscall 返回与故障安全unwrap回 ring0 |
| `kernel/lowlevel.asm` | `ring_enter`（IRETQ 帧）、`ring_current_cpl`、benign 与 `cli` fault payload |
| `kernel/isr.asm` | `isr128`（INT 0x80 入口桩） |
| `kernel/gdt.h` / `kernel/gdt.cpp` | 新增 DPL=1/2 的 64-bit code/data 段选择子；`Tss` 改为 packed 架构布局 |
| `kernel/idt.h` / `kernel/idt.cpp` | 安装 DPL=3 的 0x80 gate；`set_gate` 支持 dpl/ist；`IdtSetSyscallStack`（可选 IST1） |
| `kernel/tasking.cpp` | `interrupt_dispatch` 分发 0x80 到 `RingSyscall` |
| `kernel/shell.cpp` | `ring` 命令与 help 条目 |
| `build.bat` / `tools/build.sh` / `tools/cross_build.sh` | 编译清单加入 `ring.cpp`/`ring.obj` |

### 6.2 关键 bug：`Tss` 布局错位（已修复）

`struct Tss` 原先 `u32 reserved0` 后跟 `u64 rsp0`，自然对齐会在偏移 0x04 插入 4 字节 padding，使 `rsp0` 落在偏移 0x08、`ist[0]` 落在 0x28。但 IA-32e 硬件按**架构偏移**读 `RSP0`=0x04、`IST1`=0x24。结果是：

- CPU 从 0x04 读到的 8 字节 = `[4B padding=0 | rsp0 低32位]`，拼成非 canonical 地址 `0x71714738_00000000`；
- payload 执行 `INT 0x80` 从 CPL1→CPL0 时用这个非法栈切换 → `#GP(0)`（error code=0）→ 再切回时仍失败 → `#DF` → triple fault；
- 现象：只打印 `RING: probe r1 ...` 就死机，handler 从未进入。

修复：`#pragma pack(push,1)` 包裹 `Tss`，使每个字段严格落在架构偏移；同时把 TSS 描述符 access 从 `0xE9`（DPL=3）改为 `0x89`（DPL=0）。packed 修正后 `RSP0` 被正确读为 `r0top`，栈切换成功，`INT 0x80` 正常进入 handler。

### 6.3 QEMU/OVMF 实测结果

```
CPL1 benign  : entered=yes observed=CPL1 syscall=CPL1  PASS
CPL1 CLI test : fault vector=13 at CPL1  PASS (#GP, CPL>0 cannot cli)
CPL2 benign  : entered=yes observed=CPL2 syscall=CPL2  PASS
CPL2 CLI test : fault vector=13 at CPL2  PASS (#GP, CPL>0 cannot cli)
```

- 四项全部 PASS，无 triple fault，probe 后 shell 继续存活。
- benign probe 证明 `IRETQ→CPL1/2` 与 `INT 0x80→R0` 的双向切换是硬件真实完成的（`CS&3` 与内核回显一致）。
- `cli` fault probe 证明这是**真实硬件特权级**：CPL0-only 指令在 CPL1/2 触发 `#GP(13)`，由 `RingHandleFault` 捕获并 longjmp 回 ring0，不冲击内核。

### 6.4 验证命令

```bash
bash tools/cross_build.sh                 # 交叉编译
cp build-cross/BOOTX64.EFI /tmp/nova-esp/EFI/BOOT/BOOTX64.EFI
# QEMU/OVMF 启动，shell 中输入：ring
```

---

## 7. NVP v2 + Rust 内核 + 崩溃隔离 + 多核（本轮新增）

上一节之后用户给了一条硬约束：**程序格式必须是自己的，不许用 PE/COFF，不许 `.EXE` 后缀，不许 Windows 兼容层；浏览器内核必须用 Rust 写；任何程序崩溃必须被隔离；要真正用上多核与 L1/L2/L3。**

### 7.1 NVP v2：固定基址、零重定位

`kernel/nvp.h` 定义 64 字节 packed 头：

| 偏移 | 字段 | 说明 |
| --- | --- | --- |
| 0x00 | `magic[8]` | `4E 56 4F 53 50 52 47 01`（`NVOSPRG\1`） |
| 0x08 | `abiVersion` | 2 |
| 0x0C | `headerSize` | 64 |
| 0x10 | `imageSize` / `memSize` | 两者相等：程序自带 `.bss` 的零页由加载器补 |
| 0x1C | `entryOffset` | 相对镜像首字节 |
| 0x20 | `flags` | `NVP_FLAG_FIXED_BASE = 1` |
| 0x24 | `reserved` | **链接基址** `0x20000000` |
| 0x2C | `relocs` | 0 |

关键点：Rust 侧用 `link.ld` 把镜像固定链接到 `0x20000000`，`readelf -r` 显示无重定位，`llvm-objcopy -O binary` 出来就是可执行镜像。加载器因此**不做重定位**，只按地址映射、清 `.bss`、把 API 表指针放到 RCX 上跳进去。字符串 `MZ` 从头到尾不出现。

`NvpApi` 固定 160 字节、19 个入口（`print/fill/text/present/http_get/read_file/...`），编译期用 `const _: () = assert!(...)` 卡住每个字段的偏移，改 ABI 会在编译时报错而不是运行时炸。

### 7.2 Rust → `.NVP` 工具链

`programs/rust-browser`、`rust-hello`、`rust-crash` 三个 `no_std` crate，目标 `x86_64-unknown-none`：

- `#![no_main]` + `extern "win64" fn nvp_main(api: *const NvpApi) -> !`（与内核调用约定一致）；
- `panic = "abort"`、`lto = false`（开 LTO 会让 `llvm-objcopy` 读到 bitcode）、自定义 `link.ld`；
- `tools/build_rust_nvp.sh` 一条命令产出全部 8 个镜像，`tools/mknvp_elf.py` 负责剥段 + 打头。

实测：`BROWSER.NVP entry=+0x0 image=280008 mem=280008 relocs=0 base=0x20000000`。

### 7.3 四阶段渲染引擎（Rust）

`programs/rust-browser/src/engine.rs`：`parse → style → layout → paint`，全部在程序侧完成，内核只提供"画矩形/画字形/提交"三个原语。

本轮修掉的三个真 bug：

| 现象 | 根因 | 修法 |
| --- | --- | --- |
| 页面内容重复渲染两遍、`content_h` 涨到 15000 | `Doc::add` 把根节点(0)加成自己的 child，遍历从根无限展开 | `add()` 里加 `parent as usize != idx` 判断 |
| `<h1>` 不变大、表格/代码块背景被正文盖住 | 文本节点的样式从零算，丢掉父级继承；背景矩形在子节点之后才入队 | 拆出 `style_in(child, parent)` 继承；`DisplayList::insert_rect(at, …)` 把父盒背景**前插**到子命令之前 |
| `no Win32 call and no PE loader` 渲染成 `callando` | 每个文本节点被 `trim()`，行内标签两侧的空格全丢 | 折叠空白时保留首尾各一个空格，由行内布局决定它是真推进还是行首跳过 |

滚动条百分比也从"偏移/内容高"改成"偏移/可滚动范围"，滚到底显示 100%。

### 7.4 崩溃隔离：三层保护

1. **恢复点**：`pe_setjmp` / `pe_longjmp`，异常处理器把 `vector/rip/cr2` 打出来后 longjmp 回 `NvpRunFile`；
2. **空指针陷阱区**：进入程序前 `PagingSetPresent(0, 2 MiB, false)`，返回后恢复。恒等映射的前 2 MiB 不再可写，空指针立刻 `#PF`；
3. **私有栈 + 守卫页**：每个程序 4 MiB 私有栈（`stack_call` 切入），栈底再挖 2 MiB 未映射。栈溢出只会踩守卫页，不会踩到内核栈；
4. **IST2 故障栈**：`#PF`/`#DF` 从 TSS 的 IST2 走独立 16 KiB 栈。没有它，栈溢出的异常帧会压在坏栈上 → `#PF` → `#DF` → triple fault 整机复位。

`crashtest` 依次跑 5 个镜像，实测：

```
crashtest 1/5: null pointer write       → page fault cr2=0x40            loader returned -11
crashtest 2/5: integer divide by zero   → exception 0                    loader returned -11
crashtest 3/5: invalid opcode           → exception 6                    loader returned -11
crashtest 4/5: unbounded recursion      → page fault cr2=0x72bffe80      loader returned -11
crashtest 5/5: system descriptor load   → exception 13 err=0x18          loader returned -11
crashtest: 5 faulty programs contained, shell still running
crashtest: heap 28298/196608 KiB, 3 tasks
```

第 5 例原先写的是 `wrmsr 0xDEADBEEF`，QEMU 对未知 MSR 静默忽略，程序打完 "survived" 就 `exit(0)` —— 那等于**没测**。现在改成 `mov ax,0x18; mov ds,ax`：0x18 是 GDT 里的 TSS（系统描述符，S=0），装进数据段寄存器在任何 x86-64 上必然 `#GP(selector)`，错误码就是 `0x18`。

### 7.5 CPUID 拓扑 / 缓存 与 SMP

`kernel/cpu.cpp` 用 leaf 4 / `0x8000001D`（deterministic cache）、leaf 0xB/0x1F（SMT、core level）、`0x80000005/6`（回退）。`cpu` 命令实测：

```
brand    QEMU Virtual CPU version 2.5+
vendor   AuthenticAMD
family 15 model 107 stepping 1
4 physical core(s), 4 logical processor(s)
line size 64 B
L1 data     64 KiB  32-way  64 B line  shared by 1
L2 unified 512 KiB    full  64 B line  shared by 1
L3 unified 16384 KiB  full  64 B line  shared by 1
summary  4C/4T  L1D 64K/64B  L3 16M/64B
```

> `full` 是 CPUID 自己报的：qemu64 型号把 L2/L3 的 `EAX[9]`（fully associative）置 1 且 ways 字段留空。真机上这里会显示实际相联度；解码逻辑按 SDM 走，只在 ways 字段为空时才认这个标志。

SMP：ACPI MADT（type 0 / type 9 x2APIC，按 APIC ID 去重）→ LAPIC `MSR 0x1B` 使能 → 16 位 trampoline 拷到物理 `0x6000` → INIT-SIPI-SIPI(vector 6) → AP 在长模式下重载 GDTR/IDTR → `sti; hlt` 睡眠等 IPI。

> 这里踩过一个坑：trampoline 里写 `lgdt [ap_gdtr]` 会产生 link-time 重定位，指向内核镜像地址；拷到 `0x6000` 后 GDTR base 是错的，第一次远跳就 `#GP` → 整机复位。改成 `%define LB 0x6000` / `OFF(x) = x - ap_trampoline_start`，两标签同节差值在汇编期就是常量，`objdump -r` 确认 `.aptramp` 无重定位。

`smp bench`（8 MiB 缓冲、FNV-1a 4 轮、按核数分块）：

```
serial    1 core    11841510 cycles
parallel  4 core(s)  4682038 cycles
speedup   2.70x
ap wakes  6 (inter-processor interrupts)
checksum  F19C14A46A56
```

缓存行为（同一缓冲、同样次数的 load）：`streaming 6031522` / `blocked(L1 分块+prefetch) 5145866` / `strided(每 4 KiB 跳一次) 22198669` —— 分块比流式快 15%，跨步访问慢 3.7 倍，说明预取和分块确实吃到了缓存。

### 7.6 本轮新增/改动文件

| 文件 | 作用 |
| --- | --- |
| `kernel/nvp.h` / `kernel/nvp.cpp` | NVP 加载器：头校验、固定基址映射、私有栈+守卫页、`setjmp` 恢复点、API 表 |
| `kernel/cpu.h` / `kernel/cpu.cpp` | CPUID 拓扑与缓存层级解码、`CpuSummary()` |
| `kernel/smp.h` / `kernel/smp.cpp` | MADT 解析、AP 启动、`SmpRunParallel`、`SmpBenchmark` |
| `kernel/lowlevel.asm` | `read_cs/gdtr/idtr`、`gdt_load/load_cs`、`cpu_cpuid`、无重定位 AP trampoline |
| `kernel/paging.cpp` | `PagingSetPresent()`：按 2 MiB 页翻 PDE present 位并刷 TLB |
| `kernel/idt.cpp` | `IdtSetVector()`、IST2 故障栈 |
| `kernel/shell.cpp` | `cpu`、`smp bench`、`crashtest` 三条命令 |
| `programs/rust-browser/` | 四阶段 Rust 渲染引擎 + 示例页 |
| `programs/rust-crash/` | 5 个故障注入模式（null/div0/ud2/stack/gp） |
| `tools/build_rust_nvp.sh`、`tools/mknvp_elf.py` | Rust → `.NVP` 打包 |

### 7.7 复现

```bash
bash tools/build_rust_nvp.sh     # Rust 程序 → build-nvp/*.NVP
bash tools/cross_build.sh        # 内核 → build-cross/BOOTX64.EFI
# 放进 ESP：\EFI\BOOT\BOOTX64.EFI + \NOVAOS\*.NVP + \NOVAOS\PROGRAMS.LST
```

> `PROGRAMS.LST` 必须列全所有 `.NVP`：ESP 预加载只认清单，漏一个就会出现 `nvp: '…' is too small to be an NVP image`（文件大小读成 0），这个报错很有误导性。

shell 里：

```
cpu
smp bench
crashtest
run browser.nvp
```

---

## 8. 真正的 WiFi / DNS / TCP（本轮新增）

用户要求把之前"能发不能收"的网络层做成真的。本轮把 **L2 收发 → ARP → DNS → TCP → HTTP** 整条链路打通，并把 802.11 管理帧编解码做成真实实现。

### 8.1 先修 L2：为什么以前一个帧都收不到

| 症状 | 根因 | 修正 |
| --- | --- | --- |
| e1000e TX 描述符被读取但帧从不出网卡 | `TDLEN=16` 被硬件按 128 B 粒度抹成 0；复位后 CTRL 的 SLU 未重设；82574L 需要描述符 dcmd 的 EOP/IFCS 位 | 三个条件都补齐，但 QEMU 的 e1000e 仍不稳定 |
| virtio-net 设备枚举不到 | PCI command/status 是一个 dword，capability-list 位在**高 16 位**（bit 20），之前按 bit 4 读 | 改为 `(cs >> 16) & 0x10` |
| virtio-net TX 帧被截掉 2 字节 | VirtIO 1.0 的 `virtio_net_hdr` 是 **12 字节**（10 字段 + `num_buffers`），只留 10 字节导致前 2 字节被吃掉 | TX/RX 都按 12 字节头处理 |
| 前 7 帧之后 RX 永久停止 | 回收描述符后把 `availIdx` 写成 1,2,3…，而初始化时已经投递 16 个；avail 指针倒退，设备认为 ring 为空 | 投递 64 个 buffer，`availIdx` 严格单调递增，复用返回的 descriptor id |

`kernel/virtio_net.cpp` 现在是完整的 VirtIO 1.0 设备：读 capability 链、feature 协商（MAC + VERSION_1）、两个 virtqueue、驱动就绪后的 RX kick、同步 TX 提交、校验和无关的零拷贝收发。

### 8.2 三个"看起来对但全是错"的协议 bug

| 位置 | 错误代码 | 后果 |
| --- | --- | --- |
| `arp_resolve()` | `if (frame[20] \|\| frame[21] != 1)` 注释写 ARP reply，判断却是 **1（request）** | 每个 ARP 回复都被丢弃；DNS 看起来像硬件坏了 |
| `be16()` | 返回字节交换值，调用处又写 `>>8`/`&0xFF` | **双重交换**，所有 UDP/TCP 端口和长度都反了（80 变成 20480） |
| `NetDnsResolve()` | `udp = 14 + IP 总长` | 指到包尾；DNS 响应头被解析成垃圾 |

同一处还修了：DNS 名称解析不认识 `0xC0xx` 压缩指针；事务 ID 字节序写反；TCP 候选段用 `frame+30`（目的 IP）而不是 `frame+26`（源 IP）匹配远端地址。

### 8.3 TCP 状态机

`kernel/net.cpp` 新增 `TcpConn`：`SYN_SENT → ESTABLISHED → CLOSING → CLOSED`。

- 三次握手：本地端口和 ISN 不再是硬编码的 `0x4E50/0x12345678`；
- 每段都算伪首部 + TCP 段校验和，收到段先验证校验和、4 元组；
- 数据发送等待 ACK，超时重传最多 3 次；捎带数据存进连接的 pending 缓冲，不会丢；
- FIN 由收到方回 ACK 并发自己的 FIN，四次挥手后关闭；
- `NetHttpGet()` 改成走这套 API，HTTP/1.1 + `Host:` + `Connection: close`。

shell 新增 `tcp connect <ip> <port>` / `tcp send` / `tcp recv` / `tcp close`。

### 8.4 DNS

UDP 查询带正确的端口（源 0x4E4F、目的 53）、IP/UDP 长度、事务 ID；响应解析支持多 question、多 answer、压缩指针、A 记录，并按 `rcode` 过滤错误响应。

### 8.5 802.11（WiFi）

`kernel/wifi_80211.cpp` 是真正的 IEEE 802.11 管理帧实现，不是 UI 状态：

- `WifiParseBeacon()` 解析 SSID IE、DS Parameter Set（信道）、RSN/WPA IE，RSSI 转 0–4 格；
- `WifiProbeRequest()` / `WifiAuthFrame()`（Open System）/ `WifiAssocRequest()` 构造真实 24 字节管理头 + IE；
- `WifiParseAssocResp()` 读 status/association id；
- `WifiDerivePtk()` 用 PBKDF2-HMAC-SHA1 的 PSK 和 PRF-SHA1 派生 64 字节 PTK（KCK/KEK/TK）；
- `WifiVerifyMic()` 验证 EAPOL-Key 的 16 字节 MIC；
- `WifiOnBeacon()` 是 NIC 驱动回调：把捕获的 Beacon 喂进来就能填真实扫描列表。

QEMU 没有任何 802.11 网卡，所以 `wifi scan` 依然诚实返回 0；`wifi selftest` 用标准 Beacon 字节验证整个编解码链路：

```
802.11 selftest: PASS (beacon SSID=NovaOS-AP ch=6 RSSI bars=3 WPA2=1)
```

### 8.6 端到端验证方法

QEMU 的 user-mode 网络不回答 ARP，tap 后端在本沙箱也拿不到目标帧，所以验证用的是 **QEMU `-netdev socket`**：外部 Python 进程作为真实以太网对端，收guest 的帧、按协议回帧。

```
guest                         Python peer (socket netdev)
 ARP who-has 10.0.2.3   --->   reply 10.0.2.3 is at 52:54:00:00:00:02
 DNS A example.com      --->   DNS response: 93.184.216.34
 TCP SYN :80            --->   SYN+ACK
 TCP PSH+ACK HTTP GET   --->   ACK + PSH+ACK+FIN (HTTP/1.1 200 OK)
```

实测 shell 输出：

```
http example.com /
HTTP/1.1 200 OK
Content-Length: 51
Connection: close

<html><body><h1>NovaOS TCP works</h1></body></html>
```

`dns example.com` 单独测得 `example.com -> 93.184.216.34`。所有帧都经过真实的 virtio ring、真实校验和与真实状态机，没有走任何"直接把结果写进缓冲区"的捷径。

### 8.7 新增/改动文件

| 文件 | 作用 |
| --- | --- |
| `kernel/virtio_net.h/.cpp` | VirtIO 1.0 网卡：PCI capabilities、feature 协商、TX/RX virtqueue |
| `kernel/wifi_80211.h/.cpp` | 802.11 管理帧、Beacon 解析、WPA2 PTK/MIC |
| `kernel/wifi_crypto.h/.cpp` | 导出 HMAC-SHA1 供四步握手使用 |
| `kernel/net.h/.cpp` | ARP 修正、DNS 重写、TCP 状态机、HTTP 重构 |
| `kernel/shell.cpp` | `tcp` 命令族、`wifi selftest` |
| `tools/*.sh`、`build.bat` | 编译清单加入 `virtio_net`、`wifi_80211` |

---

## 9. WordCraft 兼容的原生 NVP 文字处理器 (nova-wordcraft)

用户要求：不用自己另写"兼容层"，而是把网上真实的 [storytold/wordcraft](https://github.com/storytold/wordcraft)
核心移植成 NovaOS 原生程序。

### 9.1 现实约束与取舍

WordCraft 全仓 43 万行 Rust，UI 基于 egui/wgpu、依赖系统字体与多个 git 外部 crate，无法在 NovaOS
裸机 `no_std` NVP 环境运行。真正可移植、且构成"WordCraft 兼容"实质的是它的 OOXML/docx 核心：

- `crates/docx` — ECMA-376 / ISO 29500 WordprocessingML 读写
- `crates/doc`  — 段落/run/样式文档模型
- `crates/geom` — pt/twips/EMU 测量

据此实现 `programs/rust-office/`（`nova-wordcraft`，`WCRAFT.NVP`）：一个真正的 NVP 程序，复用 WordCraft
的 docx 打开路径设计，而不是 PE/EXE/Windows 兼容层。

### 9.2 实现要点

| 能力 | 实现 |
| --- | --- |
| ZIP 解析 | EOCD → 中央目录 → 定位 `word/document.xml` |
| 解压 | `miniz_oxide` raw deflate（对应 WordCraft `craft-zip` 的角色），no_std + alloc |
| 分配器 | `nvalloc.rs` 把 Rust `GlobalAlloc` 桥接到 NVP `alloc`/`free`（内核 kmalloc） |
| OOXML 解析 | `<w:p>/<w:r>/<w:t>/<w:b>/<w:i>/<w:u>/<w:sz>/<w:color>/<w:pStyle>/<w:tab>/<w:br>` + 实体解码 |
| 文档模型 | 忠实复刻 wordcraft-doc 的 paragraph/run/char-props 形态 |
| UI | Word/WPS 风格 Ribbon：标题栏、选项卡、功能区组、标尺、页面视图、状态栏；NVP v3 原语 |
| 交互 | 键盘实时编辑、Tab 切换 Ribbon、方向键/翻页滚动、字数字符数统计、dirty 标志 |

### 9.3 验证

用 `python-docx` 生成真实 `.docx`（`document.xml` compress_type=8 deflate），经 BootFs manifest 预加载后在
QEMU/OVMF 中运行 `run \NOVAOS\WCRAFT.NVP`：

- 标题 "NovaOS WordCraft Test" 放大、加粗/斜体/彩色 run、4 个列表项、中文全部正确显示；
- 键盘输入在文档末尾追加 "edited in qemu"，状态栏字数 48→51，右上角出现 "Unsaved changes"；
- Tab 把高亮选项卡从 Home 切到 Insert。

### 9.4 新增/改动文件

| 文件 | 作用 |
| --- | --- |
| `programs/rust-office/` | nova-wordcraft NVP 程序（Cargo.toml、link.ld、.cargo/config、src/） |
| `src/docx.rs` | ZIP+deflate+OOXML → 文档模型（WordCraft docx 核心移植） |
| `src/nvalloc.rs` | NVP alloc/free 全局分配器 |
| `src/main.rs` | Ribbon UI + 编辑 + docx 加载 |
| `tools/build_rust_nvp.sh` | 加入 `WCRAFT.NVP` 构建 |
| `kernel/main.cpp` | BootFs 预加载清单接受 `.DOCX/.DOC/.ODT/.RTF` |
