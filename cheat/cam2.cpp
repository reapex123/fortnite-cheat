// cam2.cpp - dump around the UWorld camera pointers
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define IOCTL_READ 0x80002004UL
#define O_GENGINE  0x1C14F058ULL
#define O_VIEWPORT 0xB70ULL
#define O_WORLD    0x78ULL
#define O_GINST    0x248ULL
#define O_LOCALPL  0x38ULL
#define O_PC       0x30ULL
#define O_PAWN     0x320ULL
#define O_MESH     0x2F8ULL
#define O_C2WT     0x200ULL
#define O_CAMLOCP  0x170ULL
#define O_CAMROTP  0x180ULL

#pragma pack(push,1)
typedef struct { ULONG Pid; ULONG Pad; ULONGLONG Addr; ULONGLONG Buf; ULONG Size; ULONG Pad2; } READ_REQ;
#pragma pack(pop)

static HANDLE g_dev = INVALID_HANDLE_VALUE;
static DWORD g_pid = 0;
static double g_head[3];
static double g_dir[3];

static int rd(uint64_t a, void* b, DWORD n)
{
    READ_REQ r; DWORD br = 0;
    r.Pid = g_pid; r.Pad = 0; r.Addr = a; r.Buf = (ULONGLONG)(ULONG_PTR)b; r.Size = n; r.Pad2 = 0;
    return DeviceIoControl(g_dev, IOCTL_READ, &r, sizeof(r), &r, sizeof(r), &br, 0) ? 1 : 0;
}
static uint64_t r64(uint64_t a) { uint64_t v = 0; rd(a, &v, 8); return v; }
static int ok(uint64_t p) { return p > 0x10000 && p < 0x7FFFFFFFFFFFULL; }
static int fin(double d) { return d == d && d < 1e12 && d > -1e12; }

static void dump2(const char* tag, uint64_t a)
{
    double b[20];
    int i;
    if (!ok(a) || !rd(a, b, 160)) { printf("-- %s @ %llx read fail\n", tag, (unsigned long long)a); return; }
    printf("-- %s @ %llx --\n", tag, (unsigned long long)a);

    for (i = 0; i + 4 <= 20; i++) {
        double d = -1.0, dot = -2.0;
        if (fin(b[i]) && fin(b[i + 1]) && fin(b[i + 2])) {
            double dx = b[i] - g_head[0], dy = b[i + 1] - g_head[1], dz = b[i + 2] - g_head[2];
            d = sqrt(dx * dx + dy * dy + dz * dz);
        }
        if (fin(b[i]) && fin(b[i + 1]) && fin(b[i + 2]) && fin(b[i + 3])) {
            double x = b[i], y = b[i + 1], z = b[i + 2], w = b[i + 3];
            double m = sqrt(x * x + y * y + z * z + w * w);
            if (m > 0.9 && m < 1.1) {
                x /= m; y /= m; z /= m; w /= m;
                dot = (1 - 2 * (y * y + z * z)) * g_dir[0]
                    + (2 * (x * y + w * z)) * g_dir[1]
                    + (2 * (x * z - w * y)) * g_dir[2];
            }
        }
        printf("  +%02x  %12.4f   dhead %8.1f   qdot %6.3f\n", i * 8, b[i], d, dot);
    }
}

int main(int argc, char** argv)
{
    const char* n[] = { "\\\\.\\vnreader","\\\\.\\vnread","\\\\.\\vnreader0","\\\\.\\vn_reader" };
    int i;
    uint64_t base, ge, vp, wo, gi, lpa, lp, pc, pawn, mesh, clp, crp;
    uint16_t mz = 0;
    double feet[3], cl[3];
    float fov[4] = { 0, 0, 0, 0 };
    HANDLE h = NULL;

    if (argc < 2) { printf("usage: cam2.exe <pid>\n"); return 1; }
    g_pid = (DWORD)strtoul(argv[1], 0, 0);

    for (i = 0; i < 4; i++) {
        g_dev = CreateFileA(n[i], GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, 0, 0);
        if (g_dev != INVALID_HANDLE_VALUE) break;
    }
    if (g_dev == INVALID_HANDLE_VALUE) { printf("dev fail %lu\n", GetLastError()); return 1; }

    h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, g_pid);
    if (!h) h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, g_pid);
    if (!h) { printf("proc fail %lu\n", GetLastError()); return 1; }

    {
        typedef LONG (NTAPI* F)(HANDLE, ULONG, PVOID, ULONG, PULONG);
        PROCESS_BASIC_INFORMATION pbi; ULONG rl = 0;
        F f = (F)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess");
        memset(&pbi, 0, sizeof(pbi));
        if (!f || f(h, 0, &pbi, sizeof(pbi), &rl) < 0) { printf("peb fail\n"); return 1; }
        base = 0;
        rd((uint64_t)pbi.PebBaseAddress + 0x10, &base, 8);
    }
    if (!base || !rd(base, &mz, 2) || mz != 0x5A4D) { printf("base/mz fail\n"); return 1; }

    ge = r64(base + O_GENGINE);
    vp = ge ? r64(ge + O_VIEWPORT) : 0;
    wo = vp ? r64(vp + O_WORLD) : 0;
    gi = wo ? r64(wo + O_GINST) : 0;
    lpa = gi ? r64(gi + O_LOCALPL) : 0;
    lp = ok(lpa) ? r64(lpa) : 0;
    pc = ok(lp) ? r64(lp + O_PC) : 0;
    if (!ok(pc) || !ok(wo)) { printf("chain dead\n"); return 1; }

    pawn = r64(pc + O_PAWN);
    mesh = ok(pawn) ? r64(pawn + O_MESH) : 0;
    if (!ok(mesh)) { printf("mesh dead\n"); return 1; }

    rd(mesh + O_C2WT, feet, 24);
    g_head[0] = feet[0]; g_head[1] = feet[1]; g_head[2] = feet[2] + 90.0;

    clp = r64(wo + O_CAMLOCP);
    crp = r64(wo + O_CAMROTP);
    if (!ok(clp) || !rd(clp, cl, 24)) { printf("cam loc dead\n"); return 1; }

    g_dir[0] = g_head[0] - cl[0];
    g_dir[1] = g_head[1] - cl[1];
    g_dir[2] = g_head[2] - cl[2];
    {
        double m = sqrt(g_dir[0] * g_dir[0] + g_dir[1] * g_dir[1] + g_dir[2] * g_dir[2]);
        g_dir[0] /= m; g_dir[1] /= m; g_dir[2] /= m;
    }

    printf("head %.1f %.1f %.1f\ncam  %.1f %.1f %.1f\ndir %.3f %.3f %.3f\n\n",
        g_head[0], g_head[1], g_head[2], cl[0], cl[1], cl[2], g_dir[0], g_dir[1], g_dir[2]);

    rd(pc + 0x370, fov, 16);
    printf("pc+370 floats %.3f %.3f %.3f %.3f  (*90: %.1f %.1f %.1f %.1f)\n\n",
        fov[0], fov[1], fov[2], fov[3], fov[0] * 90.f, fov[1] * 90.f, fov[2] * 90.f, fov[3] * 90.f);

    dump2("camlocptr", clp);
    printf("\n");
    dump2("camrotptr", crp);
    return 0;
}
// END OF FILE