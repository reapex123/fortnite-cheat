#include <windows.h>
#include <stdio.h>
#include <stdint.h>

#define IOCTL_BASE   CTL_CODE(0x8000, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_READ   CTL_CODE(0x8000, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define VN_MAGIC 0x564E5244

#pragma pack(push, 8)
struct BASE_REQ
{
    ULONG Pid; ULONG Pad; WCHAR Name[64];
    ULONGLONG Out;
    ULONG Count; ULONG Found; ULONG Magic; ULONG Ver; ULONG Del; ULONG Pad3;
};
struct READ_REQ { ULONG Pid; ULONG Pad; ULONGLONG Addr; ULONGLONG Buf; ULONG Size; ULONG Pad2; };
#pragma pack(pop)

#define O_GENGINE   0x1C14F058ULL
#define O_VIEWPORT  0xB70ULL
#define O_WORLD     0x78ULL
#define O_GINSTANCE 0x248ULL
#define O_GAMESTATE 0x1D0ULL
#define O_LOCALPL   0x38ULL
#define O_PC        0x30ULL
#define O_LOCALPAWN 0x320ULL
#define O_PLAYERARR 0x290ULL
#define O_PAWNPRIV  0x2F0ULL
#define O_MESH      0x2F8ULL
#define O_BONEARR   0x660ULL

static HANDLE g_dev = INVALID_HANDLE_VALUE;
static DWORD  g_pid = 0;

static BOOL Plausible(uint64_t p)
{
    return p >= 0x10000 && p < 0x7FFFFFFFFFFFULL && (p & 3) == 0;
}

static BOOL Rd(uint64_t addr, void *buf, ULONG size)
{
    READ_REQ r;
    DWORD ret = 0;
    if (!Plausible(addr)) return FALSE;
    memset(&r, 0, sizeof(r));
    r.Pid = g_pid;
    r.Addr = addr;
    r.Buf = (ULONGLONG)(ULONG_PTR)buf;
    r.Size = size;
    return DeviceIoControl(g_dev, IOCTL_READ, &r, sizeof(r), &r, sizeof(r), &ret, NULL) != 0;
}

static uint64_t Rd64(uint64_t addr)
{
    uint64_t v = 0;
    if (!Rd(addr, &v, 8)) return 0;
    return v;
}

static HANDLE FindDev(DWORD pid)
{
    char path[160], suf[8];
    int i, k;

    for (i = 0; i < 16; i++)
    {
        if (i == 0) suf[0] = 0;
        else sprintf_s(suf, "%d", i);
        for (k = 0; k < 2; k++)
        {
            if (k == 0) sprintf_s(path, "\\\\.\\vnreader%s", suf);
            else sprintf_s(path, "\\\\.\\GLOBALROOT\\Device\\vnreader%s", suf);
            HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            if (h == INVALID_HANDLE_VALUE) continue;
            BASE_REQ br;
            DWORD ret = 0;
            memset(&br, 0, sizeof(br));
            br.Pid = pid;
            if (DeviceIoControl(h, IOCTL_BASE, &br, sizeof(br), &br, sizeof(br), &ret, NULL) &&
                br.Magic == VN_MAGIC)
            {
                printf("dev %s\n", path);
                return h;
            }
            CloseHandle(h);
        }
    }
    return INVALID_HANDLE_VALUE;
}

static uint64_t GetBase(DWORD pid)
{
    BASE_REQ br;
    DWORD ret = 0;
    memset(&br, 0, sizeof(br));
    br.Pid = pid;
    br.Name[0] = 0;
    if (!DeviceIoControl(g_dev, IOCTL_BASE, &br, sizeof(br), &br, sizeof(br), &ret, NULL)) return 0;
    return br.Out;
}

int main(int argc, char **argv)
{
    uint64_t base, world, vp, gi, lpData, lp, pc, pawn, gs, arr, ps, p2, m2, bones;
    int count = 0;

    if (argc < 2) { printf("usage: bones <pid>\n"); return 1; }
    g_pid = (DWORD)strtoul(argv[1], NULL, 10);

    g_dev = FindDev(g_pid);
    if (g_dev == INVALID_HANDLE_VALUE) { printf("no device\n"); return 1; }
    base = GetBase(g_pid);
    if (!base) { printf("no base\n"); return 1; }

    vp = Rd64(base + O_GENGINE);
    vp = Plausible(vp) ? Rd64(vp + O_VIEWPORT) : 0;
    world = Plausible(vp) ? Rd64(vp + O_WORLD) : 0;
    if (!Plausible(world)) { printf("no world\n"); return 1; }

    gi = Rd64(world + O_GINSTANCE);
    lpData = Plausible(gi) ? Rd64(gi + O_LOCALPL) : 0;
    lp = Plausible(lpData) ? Rd64(lpData) : 0;
    pc = Plausible(lp) ? Rd64(lp + O_PC) : 0;
    pawn = Plausible(pc) ? Rd64(pc + O_LOCALPAWN) : 0;
    if (!Plausible(pawn)) { printf("no pawn\n"); return 1; }

    gs = Rd64(world + O_GAMESTATE);
    arr = Plausible(gs) ? Rd64(gs + O_PLAYERARR) : 0;
    Rd(gs + O_PLAYERARR + 8, &count, 4);
    if (!Plausible(arr) || count <= 0) { printf("no array\n"); return 1; }

    for (int i = 0; i < count && i < 16; i++)
    {
        ps = Rd64(arr + (uint64_t)i * 8);
        p2 = Plausible(ps) ? Rd64(ps + O_PAWNPRIV) : 0;
        if (!Plausible(p2) || p2 == pawn) continue;
        m2 = Rd64(p2 + O_MESH);
        if (!Plausible(m2)) continue;

        bones = Rd64(m2 + O_BONEARR);
        if (!Plausible(bones)) bones = Rd64(m2 + O_BONEARR + 0x10);
        if (!Plausible(bones)) continue;

        printf("player %d mesh=%llx bones=%llx\n", i, (unsigned long long)m2, (unsigned long long)bones);

        for (int b = 0; b < 140; b += 2)
        {
            double t[3] = { 0 };
            if (!Rd(bones + (uint64_t)b * 0x60 + 0x20, t, 24)) continue;
            printf("  b%03d x=%7.1f y=%7.1f z=%7.1f\n", b, t[0], t[1], t[2]);
        }
        break;
    }
    return 0;
}