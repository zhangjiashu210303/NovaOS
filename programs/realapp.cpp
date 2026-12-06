// A normal MSVC C++ console application: static CRT + Win32.
//
// This is compiled exactly like any Windows console program (/MT, default
// startup, iostream, STL, new/delete, malloc/free).  NovaOS supplies the
// Win32 entry points the static CRT needs, so this runs unmodified as long
// as it only touches the supported subset (console, heap, timers, strings).
//
// It does not use C++ exceptions: NovaOS has no real SEH/unwinder yet.

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

struct Item {
    std::string name;
    int value;
};

int main()
{
    std::cout << "REALAPP.EXE: a normal MSVC C++ program\n";
    std::printf("  CRT : printf/snprintf/malloc/strlen all work\n");
    std::cout << "  STL : iostream + std::string + std::vector + std::sort\n";

    // std::string / std::vector / heap allocation
    std::vector<Item> items;
    for (int i = 1; i <= 6; ++i)
        items.push_back({ "item" + std::to_string(i), i * i });

    std::sort(items.begin(), items.end(),
              [](const Item& a, const Item& b) { return a.value > b.value; });

    std::cout << "  sorted squares:";
    for (const Item& it : items)
        std::cout << ' ' << it.value;
    std::cout << '\n';

    // new / delete
    int* scratch = new int[16];
    for (int i = 0; i < 16; ++i)
        scratch[i] = i * 3;
    int sum = 0;
    for (int i = 0; i < 16; ++i)
        sum += scratch[i];
    delete[] scratch;

    // malloc / free / snprintf
    char* buf = static_cast<char*>(std::malloc(64));
    std::snprintf(buf, 64, "  new[] sum=%d  strlen=%zu", sum,
                  std::strlen("NovaOS"));
    std::cout << buf << '\n';
    std::free(buf);

    // Win32 timing
    ULONGLONG t0 = GetTickCount64();
    Sleep(60);
    ULONGLONG t1 = GetTickCount64();
    std::cout << "  GetTickCount64() delta: " << (t1 - t0) << " ms\n";

    // Win32 USER32
    MessageBoxA(nullptr,
                "A normal MSVC CRT+Win32 program is running on NovaOS.\n"
                "iostream, STL, new/delete and malloc all worked.",
                "REALAPP", MB_OK);

    std::cout << "  main() returning 0\n";
    return 0;
}
