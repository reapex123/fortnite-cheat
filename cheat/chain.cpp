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
static double g_lp[3];

static bool Pl(uint64_t a) { return a >= 0x10000 && a < 0x7FFFFFFFFFFFULL && (a & 7) == 0; }

static BOOL Rd(uint64_t a, void* o, uint32_t n) {
    if (!g_dev || !Pl(a) || !n) return FALSE;
    READ_REQ r;
    memset(&r, 0, sizeof(r));
    r.Pid = g_pid; r.Addr = a; r.Buf = (ULONGLONG)o; r.Size = n;
    DWORD ret = 0;
    return DeviceIoControl(g_dev, 0x80002004, &r, sizeof(r), &r, sizeof(r), &ret, NULL);
}
static uint64_t P(uint64_t a) { uint64_t v = 0; if (!Rd(a, &v, 8)) return 0; return Pl(v) ? v : 0; }

static bool ValidPawn(uint64_t pawn, double* pos) {
    if (!pawn) return false;
    uint64_t mesh = P(pawn + 0x2F8);
    if (!mesh) return false;
    double q[4];
    if (!Rd(mesh + 0x1E0, q, 32)) return false;
    double n = sqrt(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
    if (fabs(n - 1.0) > 0.05) return false;
    if (!Rd(mesh + 0x200, pos, 24)) return false;
    for (int i = 0; i < 3; i++) if (!(pos[i] > -1e6 && pos[i] < 1e6)) return false;
    if (pos[0] == 0 && pos[1] == 0 && pos[2] == 0) return false;
    return true;
}

// scan one object for fields that point at a valid pawn
static int ScanForPawns(uint64_t obj, uint64_t lim, const char* tag) {
    int hits = 0;
    for (uint64_t off = 0; off < lim && hits < 8; off += 8) {
        uint64_t o = P(obj + off);
        if (!o) continue;
        double pos[3];
        if (!ValidPawn(o, pos)) continue;
        double dx = pos[0] - g_lp[0], dy = pos[1] - g_lp[1], dz = pos[2] - g_lp[2];
        printf("  %s+%03llx -> pawn %llx  pos %.0f %.0f %.0f  d %.0f\n", tag, off,
            (unsigned long long)o, pos[0], pos[1], pos[2], sqrt(dx*dx + dy*dy + dz*dz));
        hits++;
    }
    return hits;
}

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: chain.exe <pid>\n"); return 1; }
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

    uint64_t base = 0;
    unsigned short mz = 0;
    if (!Rd((uint64_t)pbi.peb + 0x10, &base, 8) || !Pl(base)) { printf("base fail\n"); return 1; }
    if (!Rd(base, &mz, 2) || mz != 0x5A4D) { printf("mz fail\n"); return 1; }

    uint64_t e = P(base + 0x1C14F058);
    uint64_t vp = e ? P(e + 0xB70) : 0;
    uint64_t w = vp ? P(vp + 0x78) : 0;
    uint64_t gi = w ? P(w + 0x248) : 0;
    uint64_t lp = gi ? P(gi + 0x38) : 0;
    uint64_t lp0 = lp ? P(lp) : 0;
    uint64_t pc = lp0 ? P(lp0 + 0x30) : 0;
    uint64_t pw = pc ? P(pc + 0x320) : 0;
    uint64_t gs = w ? P(w + 0x1D0) : 0;
    if (!w || !pw) { printf("chain dead\n"); return 0; }

    uint64_t lm = P(pw + 0x2F8);
    if (lm) Rd(lm + 0x200, g_lp, 24);
    printf("local pos %.0f %.0f %.0f\n\n", g_lp[0], g_lp[1], g_lp[2]);

    // walk the suspected player array and scan each state for a pawn field
    if (gs) {
        uint64_t arr = P(gs + 0x290);
        printf("gs+290 arr %llx\n", (unsigned long long)arr);
        if (arr) {
            for (int i = 0; i < 8; i++) {
                uint64_t el = P(arr + (uint64_t)i * 8);
                if (!el) { printf("  [%d] dead\n", i); continue; }
                char tag[32];
                sprintf_s(tag, "el%d", i);
                int h = ScanForPawns(el, 0x900, tag);
                printf("  [%d] el %llx -> %d pawn fields\n", i, (unsigned long long)el, h);
            }
        }
    }

    printf("\ndirect scan of world:\n");
    int total = 0;
    for (uint64_t off = 0; off < 0x8000 && total < 8; off += 8) {
        uint64_t o = P(w + off);
        if (!o) continue;
        double pos[3];
        if (!ValidPawn(o, pos)) continue;
        double dx = pos[0] - g_lp[0], dy = pos[1] - g_lp[1], dz = pos[2] - g_lp[2];
        printf("  w+%04llx -> pawn %llx pos %.0f %.0f %.0f d %.0f\n", off,
            (unsigned long long)o, pos[0], pos[1], pos[2], sqrt(dx*dx + dy*dy + dz*dz));
        total++;
    }
    printf("%d direct\n", total);
    return 0;
}