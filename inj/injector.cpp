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

#define O_UWORLD      0x176B9A78ULL
#define UWORLD_XOR    0xFFFFFFFFDC445031ULL
#define O_LOCALPLAYER 0x38
#define O_PC          0x30
#define O_CAMMGR      0x368
#define O_PAWN        0x358
#define O_GAMESTATE   0x1C8
#define O_PLAYERARRAY 0x2C8
#define O_PSPAWN      0x328
#define O_MESH        0x330
#define O_BONEARRAY   0x5F0
#define O_CAMLOC      0x170
#define O_CAMROT      0x180
#define O_CAMFOV      0x3B4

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

static BOOL Rd32(uint64_t addr, uint32_t *out)
{
    return Rd(addr, out, 4);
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
                printf("dev %s ver=%lu\n", path, br.Ver);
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

static void ScanKey(uint64_t base)
{
    uint32_t lfanew = 0, size = 0;
    const unsigned char pat[4] = { 0x31, 0x50, 0x44, 0xDC };
    unsigned char *buf;
    int hits = 0;

    if (!Rd32(base + 0x3C, &lfanew) || lfanew == 0 || lfanew > 0x1000) { printf("bad pe\n"); return; }
    if (!Rd32(base + lfanew + 0x50, &size) || size == 0 || size > 0x8000000) { printf("bad size %x\n", size); return; }
    printf("image size=%x\n", size);

    buf = (unsigned char *)malloc(0x20000);
    if (!buf) return;

    for (uint64_t off = 0; off + 0x100 < size; off += 0x1FF00)
    {
        ULONG n = (ULONG)((size - off) < 0x20000 ? (size - off) : 0x20000);
        if (!Rd(base + off, buf, n)) continue;

        for (ULONG i = 0; i + 8 < n; i++)
        {
            if (memcmp(buf + i, pat, 4) != 0) continue;

            for (int k = 1; k <= 64 && i >= (ULONG)k; k++)
            {
                unsigned char *p = buf + i - k;
                if ((p[0] != 0x48 && p[0] != 0x4C) || p[1] != 0x8B) continue;
                if (p[2] != 0x05 && p[2] != 0x0D && p[2] != 0x15 &&
                    p[2] != 0x1D && p[2] != 0x35 && p[2] != 0x3D) continue;

                int32_t disp;
                uint64_t next, tgt;
                memcpy(&disp, p + 3, 4);
                next = off + i - (uint64_t)k + 7;
                tgt = (uint64_t)((int64_t)next + disp);
                if (tgt > base && tgt < base + size)
                {
                    uint64_t v = Rd64(tgt);
                    uint64_t d = v ^ UWORLD_XOR;
                    printf("hit rva=%llx ref=%llx val=%llx dec=%llx %s\n",
                           (unsigned long long)(off + i), (unsigned long long)(tgt - base),
                           (unsigned long long)v, (unsigned long long)d,
                           Plausible(d) ? "<== plausible" : "");
                    hits++;
                }
                break;
            }
        }
    }
    printf("hits=%d\n", hits);
    free(buf);
}

static void Chain(uint64_t base)
{
    uint64_t enc = Rd64(base + O_UWORLD);
    uint64_t world = enc ^ UWORLD_XOR;
    printf("uworld raw=%llx dec=%llx %s\n", (unsigned long long)enc,
           (unsigned long long)world, Plausible(world) ? "" : "(implausible)");
    if (!Plausible(world)) return;

    uint64_t lp = Rd64(world + O_LOCALPLAYER);
    printf("localplayers=%llx\n", (unsigned long long)lp);
    if (!Plausible(lp)) return;

    uint64_t pc = Rd64(lp + O_PC);
    printf("pc=%llx\n", (unsigned long long)pc);
    if (!Plausible(pc)) return;

    uint64_t cam = Rd64(pc + O_CAMMGR);
    printf("cammgr=%llx\n", (unsigned long long)cam);
    if (Plausible(cam))
    {
        float loc[3] = { 0 }, rot[3] = { 0 }, fov = 0;
        Rd(cam + O_CAMLOC, loc, 12);
        Rd(cam + O_CAMROT, rot, 12);
        Rd(cam + O_CAMFOV, &fov, 4);
        printf("cam loc=%.1f %.1f %.1f rot=%.2f %.2f %.2f fov=%.2f\n",
               loc[0], loc[1], loc[2], rot[0], rot[1], rot[2], fov);
    }

    uint64_t gs = Rd64(world + O_GAMESTATE);
    printf("gamestate=%llx\n", (unsigned long long)gs);
    if (!Plausible(gs)) return;

    uint64_t arr = Rd64(gs + O_PLAYERARRAY);
    int count = 0;
    if (Plausible(arr)) Rd(arr + 8, &count, 4);
    printf("playerarray=%llx count=%d\n", (unsigned long long)arr, count);
    if (!Plausible(arr) || count <= 0 || count > 200) return;

    for (int i = 0; i < count && i < 8; i++)
    {
        uint64_t ps = Rd64(arr + (uint64_t)i * 8);
        if (!Plausible(ps)) continue;
        uint64_t pawn = Rd64(ps + O_PSPAWN);
        uint64_t mesh = Plausible(pawn) ? Rd64(pawn + O_MESH) : 0;
        printf("  [%d] ps=%llx pawn=%llx mesh=%llx\n", i,
               (unsigned long long)ps, (unsigned long long)pawn, (unsigned long long)mesh);
        if (!Plausible(mesh)) continue;

        uint64_t bones = Rd64(mesh + O_BONEARRAY);
        if (!Plausible(bones)) bones = Rd64(mesh + O_BONEARRAY + 0x10);
        printf("      bones=%llx\n", (unsigned long long)bones);
        if (!Plausible(bones)) continue;

        int idxs[4] = { 0, 6, 66, 110 };
        for (int b = 0; b < 4; b++)
        {
            float t[4] = { 0 };
            if (Rd(bones + (uint64_t)idxs[b] * 0x60, t, 16))
                printf("      bone[%d] %.1f %.1f %.1f %.1f\n", idxs[b], t[0], t[1], t[2], t[3]);
        }
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) { printf("usage: reader <pid> [scan]\n"); return 1; }

    g_pid = (DWORD)strtoul(argv[1], NULL, 10);
    g_dev = FindDev(g_pid);
    if (g_dev == INVALID_HANDLE_VALUE) { printf("no device\n"); return 1; }

    uint64_t base = GetBase(g_pid);
    printf("base=%llx\n", (unsigned long long)base);
    if (!base) return 1;

    if (argc > 2 && argv[2][0] == 's') ScanKey(base);
    else Chain(base);
    return 0;
}