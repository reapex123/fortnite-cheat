// overlay.cpp
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <winternl.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <stdint.h>

#define IOCTL_READ 0x80002004

#pragma pack(push,1)
typedef struct { DWORD pid; DWORD pad; UINT64 addr; void* buf; DWORD size; DWORD pad2; } READ_REQ;
#pragma pack(pop)

typedef struct { double x, y, z; } V3;
typedef struct { double x, y, z, w; } Q4;

#define R_ENGINE        0x1C14F058ULL
#define R_ENGINE_VP     0xB70
#define R_VP_WORLD      0x78
#define R_WORLD_GINST   0x248
#define R_GINST_LPA     0x38
#define R_LPA_PC        0x30
#define R_WORLD_POV     0x170
#define R_WORLD_VM      0x180
#define R_WORLD_GS      0x1D0
#define R_GS_PLAYERS    0x290
#define R_PS_PAWN       0x2F0
#define R_PC_PAWN       0x2B8
#define R_PAWN_ROOT     0x100
#define R_PAWN_MESH     0x2F8
#define R_MESH_ROOT     0x108
#define R_MESH_QUAT     0x1E0
#define R_MESH_BONES    0x660
#define R_MESH_BONES2   0x670
#define BONE_STRIDE     0x60
#define BONE_QUAT       0x00
#define BONE_TRANS      0x20

#define EYE_H           22.0
#define BOOM            (-240.0)
#define SIDE            0.0
#define FOV_V           88.0
#define MAXR            700.0
#define MINPX           45.0
#define MAXSM           64
#define LINGER_MS       400
#define MW              300
#define MROWS           6

#define JUMP_POS        300.0
#define JUMP_KEEP       3
#define SELF_R          120.0
#define POV_R           400.0
#define EASE            0.4
#define SNAP            250.0
#define D2R             0.0174532925199433
#define R2D             57.29577951308232

static int fin(double v)
{
    return (v == v) && (v > -1.0e300) && (v < 1.0e300);
}
#define finite(x) fin((double)(x))

static HANDLE g_dev = INVALID_HANDLE_VALUE;
static DWORD  g_pid = 0;
static UINT64 g_base = 0;
static DWORD  g_dbgT = 0;
static int    g_dbgN = 0, g_dbgA = 0;
static int    g_dbgS = 0;
static double g_dbgD = -1.0, g_dbgH = 0.0, g_dbgW = 0.0, g_dbgB = 0.0;
static int    g_dbgNV = 0;

static int    g_sw = 0, g_sh = 0;
static V3     g_eye, g_right, g_up, g_fwd;
static double g_fov = FOV_V;
static double g_sx = 0.0, g_sy = 0.0;
static double g_yaw = 0.0, g_pitch = 0.0, g_yawr = 0.0;

static V3     g_eyeS = { 0, 0, 0 };
static int    g_eyeOK = 0, g_rejE = 0;
static V3     g_selfS = { 0, 0, 0 };
static int    g_selfOK = 0;

static HWND    g_wnd = NULL;
static HDC     g_mem = NULL, g_srf = NULL;
static HBITMAP g_bmp = NULL, g_old = NULL, g_blank = NULL;
static RECT    g_mrect = { 0, 0, 0, 0 };
static HFONT   g_font = NULL;

static int  g_skel = 1, g_text = 1, g_menu = 0, g_hover = -1, g_quit = 0;
static int  g_di = 2;
static const double g_dsteps[5] = { 100.0, 150.0, 250.0, 400.0, 600.0 };
static const char*  g_dnames[5] = { "100 m", "150 m", "250 m", "400 m", "600 m" };

static const COLORREF g_cols[5] = {
    RGB(0, 255, 90), RGB(90, 200, 255), RGB(255, 200, 60), RGB(255, 90, 200), RGB(240, 240, 240)
};
static int g_ci = 0;

static const int SEGS[23][2] = {
    {0,1},{1,2},{2,3},{3,4},{4,5},{5,6},{6,7},{7,8},{8,9},{9,10},{10,11},
    {7,12},{12,13},{13,14},{7,15},{15,16},{16,17},
    {0,18},{18,19},{19,20},{0,21},{21,22},{22,23}
};

typedef struct {
    UINT64 pawn;
    DWORD  last;
    int    have;
    int    mask;
    double dist;
    double px[24], py[24];
} SLOT;

static SLOT g_sm[MAXSM];

static int rd(UINT64 a, void* o, DWORD n)
{
    READ_REQ r;
    r.pid = g_pid; r.pad = 0; r.addr = a; r.buf = o; r.size = n; r.pad2 = 0;
    DWORD br = 0;
    return DeviceIoControl(g_dev, IOCTL_READ, &r, sizeof(r), &r, sizeof(r), &br, NULL) ? 1 : 0;
}

static int rv(UINT64 a, UINT64& o)
{
    return rd(a, &o, 8);
}

static int r32(UINT64 a, int& o)
{
    return rd(a, &o, 4);
}

static int rdd(UINT64 a, void* o, DWORD n)
{
    return rd(a, o, n);
}

static int heapish(UINT64 p)
{
    return p > 0x10000ULL && p < 0x7FFFFFFFFFFFULL;
}

static V3 qrot(const Q4& q, const V3& v)
{
    double x = q.x, y = q.y, z = q.z, w = q.w;
    V3 r;
    r.x = (1 - 2 * (y * y + z * z)) * v.x + 2 * (x * y - w * z) * v.y + 2 * (x * z + w * y) * v.z;
    r.y = 2 * (x * y + w * z) * v.x + (1 - 2 * (x * x + z * z)) * v.y + 2 * (y * z - w * x) * v.z;
    r.z = 2 * (x * z - w * y) * v.x + 2 * (y * z + w * x) * v.y + (1 - 2 * (x * x + y * y)) * v.z;
    return r;
}

static UINT64 get_base(DWORD pid)
{
    HANDLE hp = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) return 0;
    PROCESS_BASIC_INFORMATION pbi;
    ULONG ret = 0;
    UINT64 base = 0;
    if (NtQueryInformationProcess(hp, (PROCESSINFOCLASS)0, &pbi, sizeof(pbi), &ret) == 0 && pbi.PebBaseAddress)
    {
        UINT64 peb = (UINT64)pbi.PebBaseAddress;
        UINT64 ib = 0;
        if (rd(peb + 0x10, &ib, 8) && ib)
        {
            WORD mz = 0;
            if (rd(ib, &mz, 2) && mz == 0x5A4D) base = ib;
        }
    }
    CloseHandle(hp);
    return base;
}

static void seg(HDC dc, int x1, int y1, int x2, int y2)
{
    MoveToEx(dc, x1, y1, NULL);
    LineTo(dc, x2, y2);
}

static int w2s(const V3& p, double& ox, double& oy, double& dep)
{
    V3 d = { p.x - g_eye.x, p.y - g_eye.y, p.z - g_eye.z };
    double z = d.x * g_fwd.x + d.y * g_fwd.y + d.z * g_fwd.z;
    if (z < 1.0) return 0;
    double x = d.x * g_right.x + d.y * g_right.y + d.z * g_right.z;
    double y = d.x * g_up.x + d.y * g_up.y + d.z * g_up.z;
    double f = (g_sh * 0.5) / tan(g_fov * 0.5 * D2R);
    ox = g_sw * 0.5 + (x / z) * f + g_sx;
    oy = g_sh * 0.5 - (y / z) * f + g_sy;
    dep = z;
    return 1;
}

static SLOT* slot_for(UINT64 pawn, DWORD now, int& fresh)
{
    SLOT* old = NULL; SLOT* free_s = NULL;
    for (int i = 0; i < MAXSM; i++)
    {
        if (g_sm[i].pawn == pawn && g_sm[i].pawn) { fresh = 0; g_sm[i].last = now; return &g_sm[i]; }
        if (!g_sm[i].pawn && !free_s) free_s = &g_sm[i];
        if (g_sm[i].pawn && (!old || g_sm[i].last < old->last)) old = &g_sm[i];
    }
    SLOT* s = free_s ? free_s : old;
    memset(s, 0, sizeof(SLOT));
    s->pawn = pawn; s->last = now;
    fresh = 1;
    return s;
}

static void draw_menu(HDC dc)
{
    int x = g_sw - MW - 24, y = 24;
    int hgt = 40 + MROWS * 24;
    g_mrect.left = x; g_mrect.top = y;
    g_mrect.right = x + MW; g_mrect.bottom = y + hgt;

    HBRUSH bg = CreateSolidBrush(RGB(14, 16, 22));
    HPEN bp = CreatePen(PS_SOLID, 1, RGB(46, 54, 70));
    SelectObject(dc, bg); SelectObject(dc, bp);
    RoundRect(dc, x, y, x + MW, y + hgt, 12, 12);
    DeleteObject(bg); DeleteObject(bp);

    HBRUSH acc = CreateSolidBrush(RGB(96, 214, 130));
    HPEN ap = CreatePen(PS_SOLID, 1, RGB(96, 214, 130));
    SelectObject(dc, acc); SelectObject(dc, ap);
    RoundRect(dc, x + 12, y + 12, x + 26, y + 16, 4, 4);
    DeleteObject(acc); DeleteObject(ap);

    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, g_font);
    SetTextColor(dc, RGB(230, 236, 245));
    TextOutA(dc, x + 32, y + 8, "VENICE ESP", 10);

    const char* names[MROWS] = { "skeleton", "distance text", "max distance", "colour", "reset trims", "close" };
    char vals[MROWS][24];
    sprintf_s(vals[0], "%s", g_skel ? "on" : "off");
    sprintf_s(vals[1], "%s", g_text ? "on" : "off");
    sprintf_s(vals[2], "%s", g_dnames[g_di]);
    sprintf_s(vals[3], "swatch");
    sprintf_s(vals[4], "-");
    sprintf_s(vals[5], "-");

    for (int i = 0; i < MROWS; i++)
    {
        int ry = y + 34 + i * 24;
        if (i == g_hover)
        {
            HBRUSH hb = CreateSolidBrush(RGB(38, 38, 46));
            HPEN hp2 = CreatePen(PS_SOLID, 1, RGB(38, 38, 46));
            SelectObject(dc, hb); SelectObject(dc, hp2);
            RoundRect(dc, x + 8, ry - 2, x + MW - 8, ry + 20, 6, 6);
            DeleteObject(hb); DeleteObject(hp2);
            SelectObject(dc, g_font);
        }
        SetTextColor(dc, RGB(190, 198, 210));
        TextOutA(dc, x + 14, ry, names[i], (int)strlen(names[i]));
        if (i == 3)
        {
            HBRUSH cb = CreateSolidBrush(g_cols[g_ci]);
            HPEN cp = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
            SelectObject(dc, cb); SelectObject(dc, cp);
            RoundRect(dc, x + MW - 44, ry, x + MW - 16, ry + 14, 4, 4);
            DeleteObject(cb); DeleteObject(cp);
            SelectObject(dc, g_font);
        }
        else
        {
            int tw = 0;
            SIZE sz;
            if (GetTextExtentPoint32A(dc, vals[i], (int)strlen(vals[i]), &sz)) tw = sz.cx;
            SetTextColor(dc, RGB(120, 220, 150));
            TextOutA(dc, x + MW - 16 - tw, ry, vals[i], (int)strlen(vals[i]));
        }
    }
}

static void menu_hit(int mx, int my)
{
    g_hover = -1;
    if (!g_menu) return;
    int x = g_mrect.left, y = g_mrect.top;
    for (int i = 0; i < MROWS; i++)
    {
        int ry = y + 34 + i * 24;
        if (mx >= x + 8 && mx <= x + MW - 8 && my >= ry - 2 && my <= ry + 20) g_hover = i;
    }
}

static void menu_click()
{
    switch (g_hover)
    {
    case 0: g_skel = !g_skel; break;
    case 1: g_text = !g_text; break;
    case 2: g_di = (g_di + 1) % 5; break;
    case 3: g_ci = (g_ci + 1) % 5; break;
    case 4: g_sx = 0; g_sy = 0; g_yawr = 0; break;
    case 5: g_quit = 1; break;
    }
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_LBUTTONDOWN)
    {
        POINT pt; GetCursorPos(&pt);
        ScreenToClient(h, &pt);
        menu_hit((int)pt.x, (int)pt.y);
        if (g_hover >= 0) menu_click();
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

int main(int argc, char** argv)
{
    if (argc < 2) { printf("usage: overlay <pid>\n"); return 1; }
    g_pid = (DWORD)strtoul(argv[1], NULL, 10);

    g_dev = CreateFileA("\\\\.\\vnreader", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (g_dev == INVALID_HANDLE_VALUE) { printf("device open failed %lu\n", GetLastError()); return 1; }

    g_base = get_base(g_pid);
    if (!g_base) { printf("no image base\n"); return 1; }
    printf("base=%llX\n", (unsigned long long)g_base);

    UINT64 base = g_base;

    g_sw = GetSystemMetrics(SM_CXSCREEN);
    g_sh = GetSystemMetrics(SM_CYSCREEN);

    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "vesp";
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    RegisterClassA(&wc);

    g_wnd = CreateWindowExA(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        "vesp", "vesp", WS_POPUP, 0, 0, g_sw, g_sh, NULL, NULL, wc.hInstance, NULL);
    if (!g_wnd) { printf("window failed\n"); return 1; }
    ShowWindow(g_wnd, SW_SHOW);
    SetLayeredWindowAttributes(g_wnd, RGB(0, 0, 0), 0, LWA_COLORKEY);

    HDC sdc = GetDC(g_wnd);

    g_mem = CreateCompatibleDC(sdc);
    g_bmp = CreateCompatibleBitmap(sdc, g_sw, g_sh);
    g_old = (HBITMAP)SelectObject(g_mem, g_bmp);

    g_srf = CreateCompatibleDC(sdc);
    g_blank = CreateCompatibleBitmap(sdc, g_sw, g_sh);
    SelectObject(g_srf, g_blank);

    HBRUSH kb = CreateSolidBrush(RGB(0, 0, 0));
    RECT full = { 0, 0, g_sw, g_sh };
    FillRect(g_srf, &full, kb);
    DeleteObject(kb);

    BitBlt(sdc, 0, 0, g_sw, g_sh, g_srf, 0, 0, SRCCOPY);
    ReleaseDC(g_wnd, sdc);

    g_font = CreateFontA(15, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, "Consolas");

    const int SPN[8] = { 2, 3, 4, 5, 6, 7, 8, 9 };
    const int NCK[3] = { 66, 67, 68 };
    const int AL[3] = { 10, 11, 15 }, AR[3] = { 39, 40, 44 };
    const int LL[3] = { 72, 74, 75 }, LR[3] = { 79, 81, 83 };

    int idxs[24];
    for (int k = 0; k < 8; k++) idxs[k] = SPN[k];
    for (int k = 0; k < 3; k++) idxs[8 + k] = NCK[k];
    idxs[11] = 145;
    for (int k = 0; k < 3; k++) idxs[12 + k] = AL[k];
    for (int k = 0; k < 3; k++) idxs[15 + k] = AR[k];
    for (int k = 0; k < 3; k++) idxs[18 + k] = LL[k];
    for (int k = 0; k < 3; k++) idxs[21 + k] = LR[k];

    printf("running\n");

    while (!g_quit)
    {
        if (GetAsyncKeyState(VK_END) & 0x8000) break;
        if (GetAsyncKeyState(VK_F1) & 1) g_skel = !g_skel;
        if (GetAsyncKeyState(VK_INSERT) & 1) g_text = !g_text;
        if (GetAsyncKeyState(VK_F2) & 1)
        {
            g_menu = !g_menu;
            LONG ex = GetWindowLongA(g_wnd, GWL_EXSTYLE);
            if (g_menu) ex &= ~WS_EX_TRANSPARENT; else ex |= WS_EX_TRANSPARENT;
            SetWindowLongA(g_wnd, GWL_EXSTYLE, ex);
            g_hover = -1;
        }
        if (GetAsyncKeyState(VK_OEM_4) & 1) g_sx -= 2.0;
        if (GetAsyncKeyState(VK_OEM_6) & 1) g_sx += 2.0;
        if (GetAsyncKeyState(VK_OEM_COMMA) & 1) g_sy -= 2.0;
        if (GetAsyncKeyState(VK_OEM_PERIOD) & 1) g_sy += 2.0;
        if (GetAsyncKeyState('O') & 1) g_yawr -= 3.0;
        if (GetAsyncKeyState('P') & 1) g_yawr += 3.0;
        if (GetAsyncKeyState('L') & 1) { g_sx = 0; g_sy = 0; g_yawr = 0; }

        if (g_menu)
        {
            POINT pt; GetCursorPos(&pt);
            ScreenToClient(g_wnd, &pt);
            menu_hit((int)pt.x, (int)pt.y);
        }

        UINT64 eng = 0, vp = 0, world = 0, ginst = 0, lpaArr = 0, lpa = 0, pc = 0, gs = 0;
        if (!rv(base + R_ENGINE, eng) || !eng) { Sleep(4); continue; }
        if (!rv(eng + R_ENGINE_VP, vp) || !vp) { Sleep(4); continue; }
        if (!rv(vp + R_VP_WORLD, world) || !world) { Sleep(4); continue; }
        if (!rv(world + R_WORLD_GINST, ginst) || !ginst) { Sleep(4); continue; }
        if (!rv(ginst + R_GINST_LPA, lpaArr) || !lpaArr) { Sleep(4); continue; }
        if (!rv(lpaArr, lpa) || !lpa) { Sleep(4); continue; }
        if (!rv(lpa + R_LPA_PC, pc) || !pc) { Sleep(4); continue; }

        UINT64 self = 0;
        rv(pc + R_PC_PAWN, self);
        V3 sr = { 0, 0, 0 };
        g_selfOK = 0;
        if (self && heapish(self) && rdd(self + R_PAWN_ROOT, &sr, sizeof(sr)) &&
            finite(sr.x) && finite(sr.y) && finite(sr.z) &&
            (fabs(sr.x) + fabs(sr.y) + fabs(sr.z) > 100.0))
        {
            g_selfOK = 1;
            g_selfS = sr;
        }

        UINT64 vmP = 0;
        if (!rv(world + R_WORLD_VM, vmP) || !heapish(vmP)) { Sleep(4); continue; }
        double vm[16];
        if (!rd(vmP, vm, sizeof(vm))) { Sleep(4); continue; }
        for (int k = 0; k < 16; k++) if (!finite(vm[k])) vm[k] = 0.0;

        double yw = atan2(-vm[0], vm[2]);
        double pp = asin(vm[10] > 1.0 ? 1.0 : (vm[10] < -1.0 ? -1.0 : vm[10]));
        double cp = cos(pp), sp = sin(pp), cyw = cos(yw), syw = sin(yw);

        g_fwd.x = cp * cyw; g_fwd.y = cp * syw; g_fwd.z = sp;
        g_right.x = -syw; g_right.y = cyw; g_right.z = 0.0;
        g_up.x = -sp * cyw; g_up.y = -sp * syw; g_up.z = cp;

        if (g_yawr != 0.0)
        {
            double c = cos(g_yawr * D2R), s = sin(g_yawr * D2R);
            double fx = g_fwd.x * c - g_fwd.y * s, fy = g_fwd.x * s + g_fwd.y * c;
            double rx = g_right.x * c - g_right.y * s, ry = g_right.x * s + g_right.y * c;
            g_fwd.x = fx; g_fwd.y = fy;
            g_right.x = rx; g_right.y = ry;
        }

        g_yaw = atan2(g_fwd.y, g_fwd.x) / D2R;
        double pz = g_fwd.z > 1.0 ? 1.0 : (g_fwd.z < -1.0 ? -1.0 : g_fwd.z);
        g_pitch = asin(pz) / D2R;
        g_fov = FOV_V;

        double meye[3];
        meye[0] = -(vm[0] * vm[12] + vm[1] * vm[13] + vm[2] * vm[14]);
        meye[1] = -(vm[4] * vm[12] + vm[5] * vm[13] + vm[6] * vm[14]);
        meye[2] = -(vm[8] * vm[12] + vm[9] * vm[13] + vm[10] * vm[14]);

        V3 pv = { 0, 0, 0 };
        int havePov = 0;
        {
            UINT64 povP = 0;
            if (rv(world + R_WORLD_POV, povP) && heapish(povP) && rdd(povP, &pv, sizeof(pv)) &&
                finite(pv.x) && finite(pv.y) && finite(pv.z) &&
                (fabs(pv.x) + fabs(pv.y) + fabs(pv.z) > 100.0))
            {
                havePov = 1;
                if (g_selfOK)
                {
                    double ax = pv.x - g_selfS.x, ay = pv.y - g_selfS.y, az = pv.z - g_selfS.z;
                    if (sqrt(ax * ax + ay * ay + az * az) > POV_R) havePov = 0;
                }
            }
        }

        double md = -1.0;
        int src = 0;
        int okM = finite(meye[0]) && finite(meye[1]) && finite(meye[2]) &&
                  (fabs(meye[0]) + fabs(meye[1]) + fabs(meye[2]) > 100.0);
        if (okM && g_selfOK)
        {
            double ax = meye[0] - g_selfS.x, ay = meye[1] - g_selfS.y, az = meye[2] - g_selfS.z;
            if (sqrt(ax * ax + ay * ay + az * az) > POV_R) okM = 0;
        }
        if (havePov && okM)
        {
            double dx = meye[0] - pv.x, dy = meye[1] - pv.y, dz = meye[2] - pv.z;
            md = sqrt(dx * dx + dy * dy + dz * dz);
            if (md > 60.0) okM = 0;
        }

        V3 bp = { 0, 0, 0 };
        if (okM)
        {
            bp.x = meye[0]; bp.y = meye[1]; bp.z = meye[2];
            g_eyeS = bp; g_eyeOK = 1; g_rejE = 0;
            src = 2;
        }
        else if (havePov)
        {
            double jx = pv.x - g_eyeS.x, jy = pv.y - g_eyeS.y, jz = pv.z - g_eyeS.z;
            double jl = sqrt(jx * jx + jy * jy + jz * jz);
            if (g_eyeOK && jl > JUMP_POS && g_rejE < JUMP_KEEP) { g_rejE++; pv = g_eyeS; }
            else
            {
                g_rejE = 0;
                if (!g_eyeOK) g_eyeS = pv;
                else
                {
                    g_eyeS.x += jx * 0.65; g_eyeS.y += jy * 0.65; g_eyeS.z += jz * 0.65;
                    pv = g_eyeS;
                }
                g_eyeOK = 1;
            }
            bp = pv;
            src = 1;
        }
        else if (g_selfOK) { bp = g_selfS; src = 0; }
        else { Sleep(4); continue; }

        double boom = BOOM * cos(g_pitch * D2R);
        g_eye.x = bp.x + g_fwd.x * boom + g_right.x * SIDE + g_up.x * EYE_H;
        g_eye.y = bp.y + g_fwd.y * boom + g_right.y * SIDE + g_up.y * EYE_H;
        g_eye.z = bp.z + g_fwd.z * boom + g_right.z * SIDE + g_up.z * EYE_H;

        HDC dc = g_mem;
        BitBlt(dc, 0, 0, g_sw, g_sh, g_srf, 0, 0, SRCCOPY);

        DWORD now = GetTickCount();
        UINT64 seen[256];
        int nseen = 0;
        int acc = 0;
        g_dbgS = 0; g_dbgD = -1.0; g_dbgH = 0.0; g_dbgW = 0.0; g_dbgNV = 0; g_dbgB = 0.0;

        int count = 0;
        UINT64 arr = 0;
        rv(world + R_WORLD_GS, gs);
        if (gs && rv(gs + R_GS_PLAYERS, arr) && arr)
        {
            r32(gs + R_GS_PLAYERS + 8, count);
            if (count > 0 && count < 200)
            {
                for (int i = 0; i < count; i++)
                {
                    UINT64 ps = 0;
                    if (!rv(arr + (UINT64)i * 8, ps) || !ps || !heapish(ps)) continue;
                    UINT64 pawn = 0;
                    if (!rv(ps + R_PS_PAWN, pawn) || !pawn || !heapish(pawn)) continue;
                    if (self && pawn == self) continue;

                    int dup = 0;
                    for (int k = 0; k < nseen; k++) if (seen[k] == pawn) { dup = 1; break; }
                    if (dup) continue;
                    if (nseen < 256) seen[nseen++] = pawn;
                    int first = (nseen == 1);

                    UINT64 mesh = 0;
                    if (!rv(pawn + R_PAWN_MESH, mesh) || !heapish(mesh)) continue;
                    if (first) g_dbgS = 2;
                    V3 root;
                    if (!rdd(mesh + R_MESH_ROOT, &root, sizeof(root))) continue;
                    if (!finite(root.x) || !finite(root.y) || !finite(root.z)) continue;
                    double mag = fabs(root.x) + fabs(root.y) + fabs(root.z);
                    if (mag < 100.0) continue;
                    if (first) g_dbgS = 3;

                    if (g_selfOK)
                    {
                        double ax = root.x - g_selfS.x, ay = root.y - g_selfS.y, az = root.z - g_selfS.z;
                        double hd = sqrt(ax * ax + ay * ay);
                        if (hd < SELF_R && fabs(az) < SELF_R * 4.0) continue;
                    }
                    if (first) g_dbgS = 4;

                    V3 d0 = { root.x - g_eye.x, root.y - g_eye.y, root.z - g_eye.z };
                    double dist = sqrt(d0.x * d0.x + d0.y * d0.y + d0.z * d0.z);
                    double dm = dist / 100.0;
                    if (first)
                    {
                        g_dbgD = dm;
                        g_dbgB = atan2(d0.y, d0.x) / D2R;
                        g_dbgS = 5;
                    }
                    if (dm > MAXR) continue;
                    if (dm > g_dsteps[g_di]) continue;
                    if (first) g_dbgS = 6;

                    Q4 mq;
                    if (!rdd(mesh + R_MESH_QUAT, &mq, sizeof(mq))) continue;
                    double ql = sqrt(mq.x * mq.x + mq.y * mq.y + mq.z * mq.z + mq.w * mq.w);
                    if (!finite(ql) || ql < 0.5 || ql > 1.5) continue;
                    mq.x /= ql; mq.y /= ql; mq.z /= ql; mq.w /= ql;
                    if (first) g_dbgS = 7;

                    UINT64 bones = 0;
                    if (!rv(mesh + R_MESH_BONES, bones) || !heapish(bones))
                    {
                        if (!rv(mesh + R_MESH_BONES2, bones) || !heapish(bones)) continue;
                    }
                    if (first) g_dbgS = 8;

                    double px[24], py[24];
                    int val[24];
                    memset(val, 0, sizeof(val));
                    int nv = 0;

                    for (int b = 0; b < 24; b++)
                    {
                        UINT64 ba = bones + (UINT64)idxs[b] * BONE_STRIDE;
                        Q4 bq;
                        V3 bp2;
                        if (!rdd(ba + BONE_QUAT, &bq, sizeof(bq))) continue;
                        if (!rdd(ba + BONE_TRANS, &bp2, sizeof(bp2))) continue;
                        if (!finite(bp2.x) || !finite(bp2.y) || !finite(bp2.z)) continue;
                        if (!finite(bq.x) || !finite(bq.y) || !finite(bq.z) || !finite(bq.w)) continue;
                        double bl = sqrt(bq.x * bq.x + bq.y * bq.y + bq.z * bq.z + bq.w * bq.w);
                        if (bl < 1e-6) continue;
                        bq.x /= bl; bq.y /= bl; bq.z /= bl; bq.w /= bl;

                        V3 loc = qrot(bq, bp2);
                        V3 wv = qrot(mq, loc);
                        V3 wp = { root.x + wv.x, root.y + wv.y, root.z + wv.z };

                        double sx2, sy2, dp2;
                        if (!w2s(wp, sx2, sy2, dp2)) continue;
                        if (!finite(sx2) || !finite(sy2)) continue;
                        px[b] = sx2; py[b] = sy2; val[b] = 1; nv++;
                    }
                    if (first) { g_dbgS = 9; g_dbgNV = nv; }

                    if (nv < 6) continue;

                    double top = 1e9, bot = -1e9, lft = 1e9, rgt = -1e9;
                    for (int b = 0; b < 24; b++)
                    {
                        if (!val[b]) continue;
                        if (py[b] < top) top = py[b];
                        if (py[b] > bot) bot = py[b];
                        if (px[b] < lft) lft = px[b];
                        if (px[b] > rgt) rgt = px[b];
                    }

                    double crx = px[11], cry = py[11];
                    if (val[11] && val[8])
                    {
                        crx += (px[11] - px[8]) * 0.55;
                        cry += (py[11] - py[8]) * 0.55;
                        if (cry < top) top = cry;
                    }

                    double hgt = bot - top, wid = rgt - lft;
                    if (first) { g_dbgS = 10; g_dbgH = hgt; g_dbgW = wid; }
                    if (hgt < MINPX || hgt > 3000.0) continue;
                    if (wid > 900.0) continue;

                    int fresh = 0;
                    SLOT* sm = slot_for(pawn, now, fresh);

                    for (int b = 0; b < 24; b++)
                    {
                        if (!val[b]) { continue; }
                        if (sm->have && g_skel)
                        {
                            double ax = px[b] - sm->px[b], ay = py[b] - sm->py[b];
                            if (fabs(ax) < SNAP && fabs(ay) < SNAP)
                            {
                                px[b] = sm->px[b] + ax * (1.0 - EASE);
                                py[b] = sm->py[b] + ay * (1.0 - EASE);
                            }
                        }
                        sm->px[b] = px[b]; sm->py[b] = py[b];
                    }
                    sm->have = 1;
                    sm->dist = dist;

                    double hx = px[11], hy = py[11];
                    if (val[11])
                    {
                        if (val[8])
                        {
                            hx += (px[11] - px[8]) * 0.55;
                            hy += (py[11] - py[8]) * 0.55;
                        }
                    }
                    else { hx = (lft + rgt) * 0.5; hy = top; }

                    char buf[64];
                    int bl2 = sprintf_s(buf, "%.0fm", dm);

                    int bx = (int)hx, by = (int)hy;

                    if (g_skel)
                    {
                        HPEN pen = CreatePen(PS_SOLID, 2, g_cols[g_ci]);
                        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
                        HGDIOBJ op = SelectObject(dc, pen);

                        for (int s = 0; s < 23; s++)
                        {
                            int a = SEGS[s][0], c = SEGS[s][1];
                            if (!val[a] || !val[c]) continue;
                            seg(dc, (int)px[a], (int)py[a], (int)px[c], (int)py[c]);
                        }

                        if (val[11] && val[8])
                            seg(dc, (int)px[11], (int)py[11], (int)hx, (int)hy);

                        double rad = hgt * 0.05;
                        if (rad < 3.0) rad = 3.0;
                        if (rad > 13.0) rad = 13.0;
                        Ellipse(dc, (int)(hx - rad), (int)(hy - rad), (int)(hx + rad), (int)(hy + rad));

                        SelectObject(dc, ob);
                        SelectObject(dc, op);
                        DeleteObject(pen);
                    }

                    if (g_text)
                    {
                        SetBkMode(dc, TRANSPARENT);
                        SetTextColor(dc, RGB(255, 255, 255));
                        SelectObject(dc, g_font);
                        TextOutA(dc, bx + 6, by - 20, buf, bl2);
                    }

                    if (first) g_dbgS = 11;
                    acc++;
                }
            }
        }
        g_dbgN = count;
        g_dbgA = acc;

        if (g_menu) draw_menu(dc);

        HDC sdc2 = GetDC(g_wnd);
        BitBlt(sdc2, 0, 0, g_sw, g_sh, dc, 0, 0, SRCCOPY);
        ReleaseDC(g_wnd, sdc2);

        DWORD t = GetTickCount();
        if (t - g_dbgT > 250)
        {
            g_dbgT = t;
            printf("yaw=%.1f brg=%.1f pitch=%.1f acc=%d st=%d d=%.0f h=%.0f w=%.0f\n",
                   g_yaw, g_dbgB, g_pitch, g_dbgA, g_dbgS, g_dbgD, g_dbgH, g_dbgW);
        }

        DwmFlush();
    }

    SelectObject(g_mem, g_old);
    SelectObject(g_srf, (HBITMAP)NULL);
    DeleteObject(g_bmp);
    DeleteObject(g_blank);
    DeleteObject(g_mem);
    DeleteObject(g_srf);
    DeleteObject(g_font);
    DestroyWindow(g_wnd);
    CloseHandle(g_dev);
    return 0;
}