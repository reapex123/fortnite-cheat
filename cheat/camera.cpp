#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <math.h>

typedef LONG (NTAPI *PFN_QIP)(HANDLE, ULONG, PVOID, ULONG, PULONG);
#pragma pack(push, 1)
struct READ_REQ { ULONG Pid; ULONG Pad; ULONGLONG Addr; ULONGLONG Buf; ULONG Size; ULONG Pad2; };
#pragma pack(pop)

static HANDLE g_dev = NULL;
static uint32_t g_pid = 0;
static bool Pl(uint64_t a) { return a >= 0x10000 && a < 0x7FFFFFFFFFFFULL && (a & 7) == 0; }
static BOOL Rd(uint64_t a, void* o, uint32_t n) {
    if (!g_dev || !Pl(a) || !n) return FALSE;
    READ_REQ r; memset(&r, 0, sizeof(r));
    r.Pid = g_pid; r.Addr = a; r.Buf = (ULONGLONG)o; r.Size = n;
    DWORD ret = 0;
    return DeviceIoControl(g_dev, 0x80002004, &r, sizeof(r), &r, sizeof(r), &ret, NULL);
}
static uint64_t P(uint64_t a) { uint64_t v = 0; if (!Rd(a, &v, 8)) return 0; return Pl(v) ? v : 0; }

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: camera.exe <pid>\n"); return 1; }
    g_pid = (uint32_t)atoi(argv[1]);
    char n[64];
    for (int i = 0; i < 4 && !g_dev; i++) {
        if (i == 0) sprintf_s(n, "\\\\.\\vnreader");
        else        sprintf_s(n, "\\\\.\\GLOBALROOT\\Device\\vnreader%d", i);
        HANDLE h = CreateFileA(n, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) g_dev = h;
    }
    if (!g_dev) { printf("no device\n"); return 1; }

    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, g_pid);
    PFN_QIP qip = (PFN_QIP)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess");
    struct { PVOID r1; PVOID peb; PVOID r2[2]; ULONG_PTR upid; PVOID r3; } pbi;
    memset(&pbi, 0, sizeof(pbi));
    if (!hp || !qip || qip(hp, 0, &pbi, sizeof(pbi), NULL) != 0) { printf("peb fail\n"); return 1; }
    uint64_t base = 0; unsigned short mz = 0;
    if (!Rd((uint64_t)pbi.peb + 0x10, &base, 8) || !Pl(base)) { printf("base fail\n"); return 1; }
    if (!Rd(base, &mz, 2) || mz != 0x5A4D) { printf("mz fail\n"); return 1; }

    uint64_t e = P(base + 0x1C14F058);
    uint64_t vp = e ? P(e + 0xB70) : 0;
    uint64_t w = vp ? P(vp + 0x78) : 0;
    uint64_t gi = w ? P(w + 0x248) : 0;
    uint64_t lp = gi ? P(gi + 0x38) : 0;
    uint64_t lp0 = lp ? P(lp) : 0;
    uint64_t pc = lp0 ? P(lp0 + 0x30) : 0;
    uint64_t pawn = pc ? P(pc + 0x320) : 0;
    uint64_t mesh = pawn ? P(pawn + 0x2F8) : 0;
    if (!pc || !mesh) { printf("chain dead\n"); return 0; }

    double head[3] = { 0, 0, 0 };
    Rd(mesh + 0x200, head, 24);
    printf("pc %llx  head %.0f %.0f %.0f\n\n", (unsigned long long)pc, head[0], head[1], head[2]);

    uint64_t obj = P(pc + 0x2A0);
    printf("camera manager %llx\n\n", (unsigned long long)obj);
    if (!obj) return 0;

    printf("unit quats in 0x000..0x400:\n");
    double q[4];
    for (int off = 0; off < 0x400; off += 8) {
        if (!Rd(obj + off, q, 32)) continue;
        double nn = sqrt(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
        if (fabs(nn - 1.0) > 0.02) continue;
        printf("  +%03x  %.3f %.3f %.3f %.3f  |q| %.3f\n", off, q[0], q[1], q[2], q[3], nn);
    }

    printf("\nposition-like triples in 0x000..0x400 (within 3000 of head):\n");
    double d[4];
    for (int off = 0; off < 0x400; off += 8) {
        if (!Rd(obj + off, d, 32)) continue;
        if (!(fabs(d[0]) < 2e6 && fabs(d[1]) < 2e6 && fabs(d[2]) < 2e6)) continue;
        if (d[0] == 0 && d[1] == 0 && d[2] == 0) continue;
        double dx = d[0]-head[0], dy = d[1]-head[1], dz = d[2]-head[2];
        double dist = sqrt(dx*dx + dy*dy + dz*dz);
        if (dist > 3000) continue;
        printf("  +%03x  %.1f %.1f %.1f  d %.0f\n", off, d[0], d[1], d[2], dist);
    }
    return 0;
}