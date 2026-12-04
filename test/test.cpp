#include <windows.h>
#include <winioctl.h>
#include <cstdio>
#include <cstdint>

#define IOCTL_BASE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)
struct RW_REQ { DWORD pid; void* addr; void* buf; size_t size; };

int main() {
    const wchar_t* paths[] = { L"\\\\.\\VnReader", L"\\\\.\\GLOBALROOT\\Device\\VnReader" };
    for (auto p : paths) {
        HANDLE h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        printf("%ws -> handle=%p err=%lu\n", p, h, GetLastError());
        if (h != INVALID_HANDLE_VALUE) {
            uint64_t base = 0; DWORD br = 0;
            RW_REQ r{ GetCurrentProcessId(), nullptr, &base, 0 };
            DeviceIoControl(h, IOCTL_BASE, &r, sizeof r, nullptr, 0, &br, nullptr);
            printf("  base=%llx\n", base);
        }
    }
}