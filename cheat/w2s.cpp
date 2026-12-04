// w2s.cpp - validate the view-matrix projection on the second pawn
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
#define O_GAMESTATE 0x1D0ULL
#define O_LOCALPL  0x38ULL
#define O_PC       0x30ULL
#define O_PAWN     0x320ULL
#define O_MESH     0x2F8ULL
#define O_ARR      0x290ULL
#define O_PAWNPRIV 0x2F0ULL
#define O_C2WT     0x200ULL
#define O_CAMROTP  0x180ULL
#define O_FOV      0x37CULL
#define D2R        0.017453292519943295

#pragma pack(push,1)
typedef struct { ULONG Pid; ULONG Pad; ULONGLONG Addr; ULONGLONG Buf; ULONG Size; ULONG Pad2; } READ_REQ;
#pragma pack(pop)

static HANDLE g_dev = INVALID_HANDLE_VALUE;
static DWORD g_pid = 0;
static double g_cam[3], g_r[3], g_u[3], g_f[3];
static double g_fov = 80.0;

static int rd(uint64_t a, void* b, DWORD n)
{
    READ_REQ r; DWORD br = 0;
    r.Pid = g_pid; r.Pad = 0; r.Addr = a; r.Buf = (ULONGLONG)(ULONG_PTR)b; r.Size = n; r.Pad2 = 0;
    return DeviceIoControl(g_dev, IOCTL_READ, &r, sizeof(r), &r, sizeof(r), &br, 0) ? 1 : 0;
}
static uint64_t r64(uint64_t a) { uint64_t v = 0; rd(a, &v, 8); return v; }
static int ok(uint64_t p) { return p > 0x10000 && p < 0x7FFFFFFFFFFFULL; }

static int w2s(const double p[3], double* sx, double* sy, double* dep)
{
    double d[3], vx, vy, vz, sc;
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    if (!w || !h) return 0;

    d[0] = p[0] - g_cam[0]; d[1] = p[1] - g_cam[1]; d[2] = p[2] - g_cam[2];
    vz = d[0] * g_f[0] + d[1] * g_f[1] + d[2] * g_f[2];
    if (vz < 1.0) return 0;
    vx = d[0] * g_r[0] + d[1] * g_r[1] + d[2] * g_r[2];
    vy = d[0] * g_u[0] + d[1] * g_u[1] + d[2] * g_u[2];

    sc = (w * 0.5) / tan(g_fov * 0.5 * D2R);
    *sx = w * 0.5 + (vx / vz) * sc;
    *sy = h * 0.5 - (vy / vz) * sc;
    *dep = vz;
    return 1;
}

int main(int argc, char** argv)
{
    const char* n[] = { "\\\\.\\vnreader","\\\\.\\vnread","\\\\.\\vnreader0","\\\\.\\vn_reader" };
    int i, shown = 0;
    uint64_t base, ge, vp, wo, gi, gs, lpa, lp, pc, pawn, mesh, crp, arr, seen[64];
    uint16_t mz = 0;
    double m[16], feet[3];
    float fv = 0.0f;
    HANDLE h = NULL;

    if (argc < 2) { printf("usage: w2s.exe <pid>\n"); return 1; }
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
    gs = wo ? r64(wo + O_GAMESTATE) : 0;
    lpa = gi ? r64(gi + O_LOCALPL) : 0;
    lp = ok(lpa) ? r64(lpa) : 0;
    pc = ok(lp) ? r64(lp + O_PC) : 0;
    if (!ok(pc) || !ok(wo) || !ok(gs)) { printf("chain dead\n"); return 1; }

    pawn = r64(pc + O_PAWN);
    mesh = ok(pawn) ? r64(pawn + O_MESH) : 0;
    if (!ok(mesh)) { printf("mesh dead\n"); return 1; }

    crp = r64(wo + O_CAMROTP);
    if (!ok(crp) || !rd(crp, m, 128)) { printf("cam matrix dead\n"); return 1; }

    g_cam[0] = m[12]; g_cam[1] = m[13]; g_cam[2] = m[14];
    g_r[0] = -m[0]; g_r[1] = -m[4]; g_r[2] = -m[8];
    g_u[0] = m[1];  g_u[1] = m[5];  g_u[2] = m[9];
    g_f[0] = m[2];  g_f[1] = m[6];  g_f[2] = m[10];

    rd(pc + O_FOV, &fv, 4);
    g_fov = fv * 90.0;
    if (g_fov < 30.0 || g_fov > 130.0) g_fov = 80.0;

    printf("cam %.1f %.1f %.1f  fwd %.3f %.3f %.3f  fov %.1f\n",
        g_cam[0], g_cam[1], g_cam[2], g_f[0], g_f[1], g_f[2], g_fov);

    arr = r64(gs + O_ARR);
    if (!ok(arr)) { printf("array dead\n"); return 1; }

    for (i = 0; i < 64; i++) {
        uint64_t ps = r64(arr + (uint64_t)i * 8), p2, m2;
        double head[3], hx, hy, px, py, hd, pd;
        int j, dup = 0;

        if (!ok(ps)) continue;
        p2 = r64(ps + O_PAWNPRIV);
        if (!ok(p2) || p2 == pawn) continue;
        for (j = 0; j < shown; j++) if (seen[j] == p2) dup = 1;
        if (dup || shown >= 64) continue;

        m2 = r64(p2 + O_MESH);
        if (!ok(m2)) continue;
        if (!rd(m2 + O_C2WT, feet, 24)) continue;
        head[0] = feet[0]; head[1] = feet[1]; head[2] = feet[2] + 90.0;

        seen[shown++] = p2;
        printf("pawn %llx feet %.0f %.0f %.0f  ", (unsigned long long)p2,
            feet[0], feet[1], feet[2]);

        if (!w2s(head, &hx, &hy, &hd)) { printf("head behind\n"); continue; }
        if (!w2s(feet, &px, &py, &pd)) { printf("feet behind\n"); continue; }
        printf("head %.0f,%.0f feet %.0f,%.0f depth %.0f\n", hx, hy, px, py, hd);
    }
    printf("pawns %d\n", shown);
    return 0;
}
// END OF FILE