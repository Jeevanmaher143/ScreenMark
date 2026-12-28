/*
 * ScreenMark - draw on top of any application (Windows, plain C, Win32 + GDI+)
 *
 * Two windows are used:
 *   overlay - transparent, always-on-top, covers every monitor, holds the drawing
 *   toolbar - small floating bar with tools, colors and actions
 *
 * Every action (even eraser and clear) is stored as a Shape in a list, so
 * undo/redo only moves "shapeCount" and re-renders the list.
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ------------------------------------------------------------------ */
/* GDI+ flat API (declared here because gdiplus.h targets C++)          */
/* ------------------------------------------------------------------ */
typedef struct { float X, Y; } PointF;
typedef struct { UINT32 version; void *callback; BOOL noThread, noCodecs; } GdipStartup;
typedef struct { GUID guid; ULONG count; ULONG type; void *value; } EncParam;
typedef struct { UINT count; EncParam param[1]; } EncParams;

int  WINAPI GdiplusStartup(ULONG_PTR *token, const GdipStartup *in, void *out);
void WINAPI GdiplusShutdown(ULONG_PTR token);
int WINAPI GdipCreateBitmapFromScan0(int w, int h, int stride, int fmt, BYTE *bits, void **bmp);
int WINAPI GdipDisposeImage(void *img);
int WINAPI GdipGetImageGraphicsContext(void *img, void **g);
int WINAPI GdipCreateFromHDC(HDC dc, void **g);
int WINAPI GdipDeleteGraphics(void *g);
int WINAPI GdipGraphicsClear(void *g, DWORD argb);
int WINAPI GdipSetSmoothingMode(void *g, int mode);
int WINAPI GdipSetCompositingMode(void *g, int mode);
int WINAPI GdipSetClipRectI(void *g, int x, int y, int w, int h, int mode);
int WINAPI GdipResetWorldTransform(void *g);
int WINAPI GdipTranslateWorldTransform(void *g, float x, float y, int order);
int WINAPI GdipScaleWorldTransform(void *g, float x, float y, int order);
int WINAPI GdipCreatePen1(DWORD argb, float width, int unit, void **pen);
int WINAPI GdipDeletePen(void *pen);
int WINAPI GdipSetPenLineCap197819(void *pen, int start, int end, int dash);
int WINAPI GdipSetPenLineJoin(void *pen, int join);
int WINAPI GdipCreateSolidFill(DWORD argb, void **brush);
int WINAPI GdipDeleteBrush(void *brush);
int WINAPI GdipDrawLines(void *g, void *pen, const PointF *pts, int n);
int WINAPI GdipDrawRectangle(void *g, void *pen, float x, float y, float w, float h);
int WINAPI GdipDrawEllipse(void *g, void *pen, float x, float y, float w, float h);
int WINAPI GdipFillRectangle(void *g, void *brush, float x, float y, float w, float h);
int WINAPI GdipFillEllipse(void *g, void *brush, float x, float y, float w, float h);
int WINAPI GdipFillPolygon(void *g, void *brush, const PointF *pts, int n, int mode);
int WINAPI GdipSaveImageToFile(void *img, const WCHAR *file, const CLSID *enc, const EncParams *p);

#define FMT_PARGB 0x000E200B
#define FMT_RGB32 0x00022009

/* ------------------------------------------------------------------ */
/* State                                                                */
/* ------------------------------------------------------------------ */
typedef enum { T_PEN, T_HIGHLIGHT, T_RECT, T_ELLIPSE, T_ARROW, T_ERASER, T_CLEAR } Tool;

typedef struct {
    Tool tool;
    DWORD color;    /* 0xRRGGBB */
    float size;
    PointF *pts;
    int n, cap;
} Shape;

typedef struct {    /* 32-bit surface usable from both GDI and GDI+ */
    HDC dc;
    HBITMAP bmp, old;
    DWORD *bits;
    void *image, *g;
} Surface;

enum { HK_TOGGLE = 1, HK_SAVE, HK_CLEAR, HK_QUIT };
enum { B_DRAW = 100, B_UNDO, B_REDO, B_CLEAR, B_SMALLER, B_BIGGER, B_SAVE, B_EXIT, B_MORE, B_COLOR = 200 };

static const DWORD COLORS[] = { 0xFF3B30, 0xFF9500, 0xFFE600, 0x34C759, 0x0A84FF, 0xAF52DE, 0xFFFFFF, 0x000000 };
#define NCOLORS ((int)(sizeof COLORS / sizeof *COLORS))
/* Toolbar order: the first two (black, red) always show, the rest when expanded. */
static const int COLOR_ORDER[NCOLORS] = { 7, 0, 1, 2, 3, 4, 5, 6 };
#define NDEFAULT 2
#define MINSIZE 1
#define MAXSIZE 20

typedef struct { int id; RECT rc; const WCHAR *tip; } Button;

static HINSTANCE inst;
static HWND overlay, toolbar, previousWindow;
static int screenX, screenY, screenW, screenH;
static Surface canvas, frame;       /* finished shapes / what is on screen */

static Shape *shapes;
static int shapeCount, shapeTotal, shapeCap;  /* [count,total) can be redone */

static Tool tool = T_PEN;
static DWORD color = 0xFF3B30;
static int size = 4;
static BOOL drawMode, dragging, busy, colorsOpen;

static Button buttons[40];
static int buttonCount, hoverId = -1, pressedId = -1;
static float ui = 1.0f;             /* DPI scale */
#define PX(v) ((int)((v) * ui + 0.5f))

/* ------------------------------------------------------------------ */
/* Drawing                                                              */
/* ------------------------------------------------------------------ */
static void SurfaceFree(Surface *s)
{
    if (s->g) GdipDeleteGraphics(s->g);
    if (s->image) GdipDisposeImage(s->image);
    if (s->dc) { SelectObject(s->dc, s->old); DeleteDC(s->dc); }
    if (s->bmp) DeleteObject(s->bmp);
    memset(s, 0, sizeof *s);
}

static BOOL SurfaceInit(Surface *s, int w, int h, int format)
{
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;     /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    memset(s, 0, sizeof *s);
    s->dc = CreateCompatibleDC(NULL);
    s->bmp = CreateDIBSection(s->dc, &bi, DIB_RGB_COLORS, (void **)&s->bits, NULL, 0);
    if (!s->bmp) { DeleteDC(s->dc); memset(s, 0, sizeof *s); return FALSE; }
    s->old = SelectObject(s->dc, s->bmp);
    if (GdipCreateBitmapFromScan0(w, h, w * 4, format, (BYTE *)s->bits, &s->image) ||
        GdipGetImageGraphicsContext(s->image, &s->g)) {
        SurfaceFree(s);
        return FALSE;
    }
    return TRUE;
}

static float StrokeWidth(const Shape *s)
{
    if (s->tool == T_HIGHLIGHT) return s->size * 4 + 6;
    if (s->tool == T_ERASER) return s->size * 5 + 6;
    return s->size;
}

static void DrawArrow(void *g, void *pen, void *brush, PointF a, PointF b, float width)
{
    float dx = b.X - a.X, dy = b.Y - a.Y, len = sqrtf(dx * dx + dy * dy);
    float head = 10 + width * 3, half;
    PointF shaft[2], tri[3];
    if (len < 1) return;
    if (head > len) head = len;
    half = head * 0.5f;
    dx /= len; dy /= len;
    shaft[0] = a;
    shaft[1].X = b.X - dx * head * 0.9f;
    shaft[1].Y = b.Y - dy * head * 0.9f;
    tri[0] = b;
    tri[1].X = b.X - dx * head - dy * half; tri[1].Y = b.Y - dy * head + dx * half;
    tri[2].X = b.X - dx * head + dy * half; tri[2].Y = b.Y - dy * head - dx * half;
    if (len > head) GdipDrawLines(g, pen, shaft, 2);
    GdipFillPolygon(g, brush, tri, 3, 0);
}

static void DrawShape(void *g, const Shape *s)
{
    void *pen = NULL, *brush = NULL;
    float w = StrokeWidth(s), x, y, cx, cy;
    DWORD argb = s->color | (s->tool == T_HIGHLIGHT ? 0x60000000 : 0xFF000000);

    if (s->tool == T_CLEAR) { GdipGraphicsClear(g, 0); return; }
    if (s->n < 1) return;

    if (s->tool == T_ERASER) {      /* overwrite pixels with "nothing" */
        argb = 0;
        GdipSetCompositingMode(g, 1);
        GdipSetSmoothingMode(g, 3);
    } else {
        GdipSetCompositingMode(g, 0);
        GdipSetSmoothingMode(g, 4);
    }
    GdipCreatePen1(argb, w, 2, &pen);
    GdipCreateSolidFill(argb, &brush);

    if (s->tool == T_PEN || s->tool == T_HIGHLIGHT || s->tool == T_ERASER) {
        GdipSetPenLineCap197819(pen, 2, 2, 0);
        GdipSetPenLineJoin(pen, 2);
        if (s->n == 1)
            GdipFillEllipse(g, brush, s->pts[0].X - w / 2, s->pts[0].Y - w / 2, w, w);
        else
            GdipDrawLines(g, pen, s->pts, s->n);
    } else if (s->n == 2) {
        x = min(s->pts[0].X, s->pts[1].X); cx = fabsf(s->pts[1].X - s->pts[0].X);
        y = min(s->pts[0].Y, s->pts[1].Y); cy = fabsf(s->pts[1].Y - s->pts[0].Y);
        if (s->tool == T_RECT) GdipDrawRectangle(g, pen, x, y, cx, cy);
        else if (s->tool == T_ELLIPSE) GdipDrawEllipse(g, pen, x, y, cx, cy);
        else DrawArrow(g, pen, brush, s->pts[0], s->pts[1], w);
    }
    GdipDeleteBrush(brush);
    GdipDeletePen(pen);
    GdipSetCompositingMode(g, 0);
}

/* Rebuild part of the overlay (NULL = everything) and push it to the screen. */
static void Present(const RECT *area)
{
    RECT all = { 0, 0, screenW, screenH }, r;
    POINT dst = { screenX, screenY }, src = { 0, 0 };
    SIZE sz = { screenW, screenH };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UPDATELAYEREDWINDOWINFO info = {0};
    int x, y;

    if (!frame.bits) return;
    if (!area) r = all;
    else if (!IntersectRect(&r, area, &all)) return;

    GdiFlush();
    for (y = r.top; y < r.bottom; y++)
        memcpy(frame.bits + (size_t)y * screenW + r.left,
               canvas.bits + (size_t)y * screenW + r.left, (size_t)(r.right - r.left) * 4);

    if (dragging) {
        GdipSetClipRectI(frame.g, r.left, r.top, r.right - r.left, r.bottom - r.top, 0);
        DrawShape(frame.g, &shapes[shapeCount]);
    }
    /* Fully transparent pixels let clicks fall through, so while drawing
       keep every pixel at an invisible alpha of 1. */
    if (drawMode)
        for (y = r.top; y < r.bottom; y++) {
            DWORD *p = frame.bits + (size_t)y * screenW;
            for (x = r.left; x < r.right; x++)
                if (!(p[x] >> 24)) p[x] = 0x01000000;
        }

    info.cbSize = sizeof info;
    info.pptDst = &dst;
    info.psize = &sz;
    info.hdcSrc = frame.dc;
    info.pptSrc = &src;
    info.pblend = &bf;
    info.dwFlags = ULW_ALPHA;
    info.prcDirty = &r;
    UpdateLayeredWindowIndirect(overlay, &info);
}

static void RenderAll(void)
{
    int i, first = 0;
    if (!canvas.g) return;
    for (i = 0; i < shapeCount; i++)
        if (shapes[i].tool == T_CLEAR) first = i;
    GdipGraphicsClear(canvas.g, 0);
    for (i = first; i < shapeCount; i++) DrawShape(canvas.g, &shapes[i]);
    Present(NULL);
}

static BOOL ResizeToDesktop(void)
{
    screenX = GetSystemMetrics(SM_XVIRTUALSCREEN);
    screenY = GetSystemMetrics(SM_YVIRTUALSCREEN);
    screenW = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    screenH = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    SurfaceFree(&canvas);
    SurfaceFree(&frame);
    if (!SurfaceInit(&canvas, screenW, screenH, FMT_PARGB) ||
        !SurfaceInit(&frame, screenW, screenH, FMT_PARGB)) return FALSE;
    RenderAll();
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Shape list                                                           */
/* ------------------------------------------------------------------ */
static BOOL AddPoint(Shape *s, float x, float y)
{
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 32;
        PointF *p = realloc(s->pts, cap * sizeof *p);
        if (!p) return FALSE;
        s->pts = p;
        s->cap = cap;
    }
    s->pts[s->n].X = x;
    s->pts[s->n].Y = y;
    s->n++;
    return TRUE;
}

/* Prepare shapes[shapeCount]; a new action discards the redo history. */
static Shape *NewShape(Tool t)
{
    Shape *s;
    while (shapeTotal > shapeCount) free(shapes[--shapeTotal].pts);
    if (shapeCount == shapeCap) {
        int cap = shapeCap ? shapeCap * 2 : 64;
        s = realloc(shapes, cap * sizeof *s);
        if (!s) return NULL;
        shapes = s;
        shapeCap = cap;
    }
    s = &shapes[shapeCount];
    memset(s, 0, sizeof *s);
    s->tool = t;
    s->color = color;
    s->size = size * ui;
    return s;
}

static void Undo(void)
{
    if (!dragging && shapeCount > 0) { shapeCount--; RenderAll(); InvalidateRect(toolbar, NULL, FALSE); }
}

static void Redo(void)
{
    if (!dragging && shapeCount < shapeTotal) { shapeCount++; RenderAll(); InvalidateRect(toolbar, NULL, FALSE); }
}

static void ClearAll(void)
{
    if (dragging || !shapeCount || shapes[shapeCount - 1].tool == T_CLEAR) return;
    if (!NewShape(T_CLEAR)) return;
    shapeTotal = ++shapeCount;
    RenderAll();
    InvalidateRect(toolbar, NULL, FALSE);
}

static void GrowRect(RECT *r, PointF p, float pad)
{
    r->left = min(r->left, (LONG)(p.X - pad));
    r->top = min(r->top, (LONG)(p.Y - pad));
    r->right = max(r->right, (LONG)(p.X + pad) + 1);
    r->bottom = max(r->bottom, (LONG)(p.Y + pad) + 1);
}

static const RECT EMPTY = { 0x7FFFFFF, 0x7FFFFFF, -0x7FFFFFF, -0x7FFFFFF };

static void BeginStroke(int x, int y)
{
    RECT r = EMPTY;
    Shape *s = NewShape(tool);
    if (!s || !AddPoint(s, (float)x, (float)y)) return;
    dragging = TRUE;
    SetCapture(overlay);
    GrowRect(&r, s->pts[0], StrokeWidth(s) + 2);
    Present(&r);
}

static void MoveStroke(int x, int y, BOOL constrain)
{
    Shape *s = &shapes[shapeCount];
    RECT r = EMPTY;
    PointF p = { (float)x, (float)y };
    float pad;

    if (s->tool == T_PEN || s->tool == T_HIGHLIGHT || s->tool == T_ERASER) {
        PointF last = s->pts[s->n - 1];
        if ((last.X == p.X && last.Y == p.Y) || !AddPoint(s, p.X, p.Y)) return;
        pad = StrokeWidth(s) + 2;
        GrowRect(&r, last, pad);
        GrowRect(&r, p, pad);
    } else {
        pad = 14 + StrokeWidth(s) * 4;
        if (constrain && s->tool != T_ARROW) {      /* Shift = square / circle */
            float dx = p.X - s->pts[0].X, dy = p.Y - s->pts[0].Y;
            float m = max(fabsf(dx), fabsf(dy));
            p.X = s->pts[0].X + (dx < 0 ? -m : m);
            p.Y = s->pts[0].Y + (dy < 0 ? -m : m);
        }
        GrowRect(&r, s->pts[0], pad);
        if (s->n == 2) { GrowRect(&r, s->pts[1], pad); s->pts[1] = p; }
        else if (!AddPoint(s, p.X, p.Y)) return;
        GrowRect(&r, p, pad);
    }
    Present(&r);
}

static void EndStroke(void)
{
    Shape *s = &shapes[shapeCount];
    BOOL shape = s->tool == T_RECT || s->tool == T_ELLIPSE || s->tool == T_ARROW;
    if (!dragging) return;
    dragging = FALSE;
    if (shape && s->n < 2) {        /* a click without a drag */
        free(s->pts);
        memset(s, 0, sizeof *s);
    } else {
        DrawShape(canvas.g, s);
        shapeTotal = ++shapeCount;
    }
    Present(NULL);
    InvalidateRect(toolbar, NULL, FALSE);
}

/* ------------------------------------------------------------------ */
/* Actions                                                              */
/* ------------------------------------------------------------------ */
static void SetDrawMode(BOOL on)
{
    LONG_PTR ex = GetWindowLongPtr(overlay, GWL_EXSTYLE);
    if (dragging) ReleaseCapture();
    if (on && !drawMode) previousWindow = GetForegroundWindow();
    drawMode = on;
    SetWindowLongPtr(overlay, GWL_EXSTYLE, on ? ex & ~(LONG_PTR)WS_EX_TRANSPARENT : ex | WS_EX_TRANSPARENT);
    SetWindowPos(overlay, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(toolbar, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Present(NULL);
    if (on) SetForegroundWindow(overlay);
    else if (GetForegroundWindow() == overlay && IsWindow(previousWindow)) SetForegroundWindow(previousWindow);
    InvalidateRect(toolbar, NULL, FALSE);
}

static void SelectTool(Tool t)
{
    if (dragging) return;
    tool = t;
    if (!drawMode) SetDrawMode(TRUE);
    InvalidateRect(toolbar, NULL, FALSE);
}

static void ShowColors(BOOL open);

static void SelectColor(int i)
{
    color = COLORS[i];
    if (tool == T_ERASER) tool = T_PEN;
    if (colorsOpen) ShowColors(FALSE);
    InvalidateRect(toolbar, NULL, FALSE);
}

static void ChangeSize(int d)
{
    size = max(MINSIZE, min(MAXSIZE, size + d));
    InvalidateRect(toolbar, NULL, FALSE);
}

static BOOL WriteImage(Surface *shot, const WCHAR *path, BOOL jpg)
{
    static const CLSID png  = { 0x557CF406, 0x1A04, 0x11D3, { 0x9A, 0x73, 0, 0, 0xF8, 0x1E, 0xF3, 0x2E } };
    static const CLSID jpeg = { 0x557CF401, 0x1A04, 0x11D3, { 0x9A, 0x73, 0, 0, 0xF8, 0x1E, 0xF3, 0x2E } };
    static const GUID quality = { 0x1D5BE4B5, 0xFA4A, 0x452D, { 0x9C, 0xDD, 0x5D, 0xB3, 0x51, 0x05, 0xE7, 0xEB } };
    ULONG q = 95;
    EncParams p;
    p.count = 1;
    p.param[0].guid = quality;
    p.param[0].count = 1;
    p.param[0].type = 4;
    p.param[0].value = &q;
    GdiFlush();
    return GdipSaveImageToFile(shot->image, path, jpg ? &jpeg : &png, jpg ? &p : NULL) == 0;
}

/* ---- Area selection: the captured screen is shown frozen and dimmed ---- */
/* After an area is picked, Save / Copy / Delete buttons wait for a decision. */
enum { SEL_ACTIVE, SEL_SAVE, SEL_COPY, SEL_CANCEL };
#define SEL_BUTTONS 3
static const WCHAR *const SEL_NAMES[SEL_BUTTONS] = { L"Save", L"Copy", L"Delete" };
static struct {
    int state, w, h;
    BOOL drag, picked;
    POINT from, to;
    RECT area, btn[SEL_BUTTONS];    /* valid once picked */
    int hover, pressed;
    Surface *shot, dim, back;
    HFONT font;
} sel;

static RECT SelRect(void)
{
    RECT r = { min(sel.from.x, sel.to.x), min(sel.from.y, sel.to.y),
               max(sel.from.x, sel.to.x), max(sel.from.y, sel.to.y) };
    return r;
}

static RECT MonitorArea(int x, int y)     /* monitor at x,y in selection coordinates */
{
    MONITORINFO mi = { .cbSize = sizeof mi };
    POINT pt = { x + screenX, y + screenY };
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    OffsetRect(&mi.rcMonitor, -screenX, -screenY);
    return mi.rcMonitor;
}

/* Below the area if there is room, otherwise inside it, otherwise above it. */
static void PlaceSelButtons(void)
{
    RECT a = sel.area, m = MonitorArea((a.left + a.right) / 2, (a.top + a.bottom) / 2);
    int w = PX(84), h = PX(34), gap = PX(6), total = SEL_BUTTONS * w + (SEL_BUTTONS - 1) * gap;
    int x = max(m.left + gap, min(a.right - total, m.right - total - gap)), y = a.bottom + PX(10), i;
    if (y + h > m.bottom) y = a.bottom - a.top > h * 3 ? min(a.bottom, m.bottom) - h - PX(10)
                                                      : a.top - PX(40) - h;
    for (i = 0; i < SEL_BUTTONS; i++, x += w + gap) SetRect(&sel.btn[i], x, y, x + w, y + h);
}

static int HitSelButton(LPARAM lp)
{
    POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    int i;
    if (sel.picked && !sel.drag)
        for (i = 0; i < SEL_BUTTONS; i++) if (PtInRect(&sel.btn[i], p)) return i;
    return -1;
}

static void PaintSelButtons(HDC dc)
{
    static const COLORREF fill[] = { RGB(47, 111, 237), RGB(58, 62, 71), RGB(176, 42, 48) };
    static const COLORREF lit[] = { RGB(84, 141, 255), RGB(86, 92, 105), RGB(214, 62, 68) };
    HGDIOBJ old = SelectObject(dc, sel.font);
    int i;
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);
    for (i = 0; i < SEL_BUTTONS; i++) {
        HBRUSH b = CreateSolidBrush(i == sel.hover ? lit[i] : fill[i]);
        FillRect(dc, &sel.btn[i], b);
        DeleteObject(b);
        DrawTextW(dc, SEL_NAMES[i], -1, &sel.btn[i], DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(dc, old);
}

static void SelLabel(HDC dc, const WCHAR *text, int x, int y, BOOL center)
{
    RECT r = { 0, 0, 0, 0 };
    int w, h;
    HGDIOBJ old = SelectObject(dc, sel.font);
    DrawTextW(dc, text, -1, &r, DT_CALCRECT | DT_SINGLELINE);
    w = r.right + PX(16);
    h = r.bottom + PX(8);
    if (center) x -= w / 2;
    SetRect(&r, x, y, x + w, y + h);
    FillRect(dc, &r, GetStockObject(BLACK_BRUSH));
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old);
}

static void PaintSelection(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps), b = sel.back.dc;
    RECT p = ps.rcPaint;
    int w = p.right - p.left, h = p.bottom - p.top;

    BitBlt(b, p.left, p.top, w, h, sel.dim.dc, p.left, p.top, SRCCOPY);
    if (sel.drag || sel.picked) {
        RECT r = sel.drag ? SelRect() : sel.area, edge = r;
        WCHAR text[40];
        HBRUSH blue = CreateSolidBrush(RGB(90, 169, 255));
        int i, y = r.top - PX(32);
        BitBlt(b, r.left, r.top, r.right - r.left, r.bottom - r.top, sel.shot->dc, r.left, r.top, SRCCOPY);
        for (i = 0; i < PX(2); i++) { InflateRect(&edge, 1, 1); FrameRect(b, &edge, blue); }
        DeleteObject(blue);
        swprintf(text, 40, L"%d x %d", (int)(r.right - r.left), (int)(r.bottom - r.top));
        SelLabel(b, text, r.left, y < 0 ? r.top + PX(6) : y, FALSE);
        if (!sel.drag) PaintSelButtons(b);
    } else {
        /* primary monitor starts at screen position 0,0 */
        SelLabel(b, L"Drag to select an area   |   Click for the full screen   |   Esc to cancel",
                 GetSystemMetrics(SM_CXSCREEN) / 2 - screenX, PX(24) - screenY, TRUE);
    }
    BitBlt(dc, p.left, p.top, w, h, b, p.left, p.top, SRCCOPY);
    EndPaint(hwnd, &ps);
}

static void MoveSelection(HWND hwnd, LPARAM lp)
{
    RECT a = SelRect(), b, u;
    sel.to.x = max(0, min(sel.w, GET_X_LPARAM(lp)));
    sel.to.y = max(0, min(sel.h, GET_Y_LPARAM(lp)));
    b = SelRect();
    SetRect(&u, min(a.left, b.left) - PX(6), min(a.top, b.top) - PX(40),
            max(a.right, b.right) + PX(180), max(a.bottom, b.bottom) + PX(40));
    InvalidateRect(hwnd, &u, FALSE);
}

static LRESULT CALLBACK SelectProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_LBUTTONDOWN:
        sel.pressed = HitSelButton(lp);
        if (sel.pressed >= 0) return 0;
        sel.from.x = GET_X_LPARAM(lp);
        sel.from.y = GET_Y_LPARAM(lp);
        sel.to = sel.from;
        sel.drag = TRUE;
        SetCapture(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_MOUSEMOVE:
        if (sel.drag) MoveSelection(hwnd, lp);
        else if (HitSelButton(lp) != sel.hover) {
            sel.hover = HitSelButton(lp);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursor(NULL, sel.hover >= 0 ? IDC_HAND : IDC_CROSS));
        return TRUE;
    case WM_LBUTTONUP:
        if (sel.pressed >= 0) {
            if (HitSelButton(lp) == sel.pressed) sel.state = SEL_SAVE + sel.pressed;
            sel.pressed = -1;
            return 0;
        }
        if (!sel.drag) return 0;
        MoveSelection(hwnd, lp);
        sel.drag = FALSE;
        ReleaseCapture();
        {
            RECT r = SelRect();
            if (r.right - r.left >= 5 && r.bottom - r.top >= 5) sel.area = r;
            else if (!sel.picked) sel.area = MonitorArea(sel.from.x, sel.from.y);   /* plain click */
        }
        sel.picked = TRUE;
        PlaceSelButtons();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_CAPTURECHANGED:
        if (sel.state == SEL_ACTIVE && sel.drag) {  /* interrupted: start over */
            sel.drag = FALSE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) sel.state = SEL_CANCEL;
        else if (sel.picked && !sel.drag) {
            BOOL ctrl = GetKeyState(VK_CONTROL) < 0;
            if (wp == VK_RETURN || (ctrl && wp == 'S')) sel.state = SEL_SAVE;
            else if (ctrl && wp == 'C') sel.state = SEL_COPY;
            else if (wp == VK_DELETE) sel.state = SEL_CANCEL;
        }
        return 0;
    case WM_RBUTTONUP:
    case WM_CLOSE:
    case WM_DISPLAYCHANGE:
        sel.state = SEL_CANCEL;
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintSelection(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* Let the user pick part of "shot" (a plain click picks the whole monitor) and
   what to do with it. Returns SEL_SAVE, SEL_COPY or SEL_CANCEL. */
static int SelectArea(Surface *shot, RECT *out)
{
    WNDCLASSW wc = {0};
    BLENDFUNCTION half = { AC_SRC_OVER, 0, 120, 0 };
    RECT all = { 0, 0, screenW, screenH };
    HWND hwnd = NULL;
    MSG msg;

    memset(&sel, 0, sizeof sel);
    sel.hover = sel.pressed = -1;
    sel.state = SEL_CANCEL;
    sel.shot = shot;
    sel.w = screenW;
    sel.h = screenH;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_CROSS);
    wc.lpfnWndProc = SelectProc;
    wc.lpszClassName = L"ScreenMarkSelect";
    RegisterClassW(&wc);            /* fails harmlessly after the first time */

    if (SurfaceInit(&sel.dim, sel.w, sel.h, FMT_RGB32) && SurfaceInit(&sel.back, sel.w, sel.h, FMT_RGB32)) {
        /* new surfaces are black, so blending the shot in darkens it */
        GdiAlphaBlend(sel.dim.dc, 0, 0, sel.w, sel.h, shot->dc, 0, 0, sel.w, sel.h, half);
        sel.font = CreateFontW(-PX(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                               CLEARTYPE_QUALITY, 0, L"Segoe UI");
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"ScreenMarkSelect", L"ScreenMark selection",
                               WS_POPUP, screenX, screenY, sel.w, sel.h, NULL, NULL, inst, NULL);
    }
    if (hwnd) {
        sel.state = SEL_ACTIVE;
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        while (sel.state == SEL_ACTIVE) {
            if (GetMessageW(&msg, NULL, 0, 0) <= 0) {
                PostQuitMessage((int)msg.wParam);
                sel.state = SEL_CANCEL;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!IntersectRect(out, &sel.area, &all)) sel.state = SEL_CANCEL;
        DestroyWindow(hwnd);
    }
    if (sel.font) DeleteObject(sel.font);
    SurfaceFree(&sel.dim);
    SurfaceFree(&sel.back);
    return sel.state;
}

/* Put the image on the clipboard as a 24-bit bitmap, which every app can paste. */
static BOOL CopyToClipboard(Surface *img, int w, int h)
{
    int stride = (w * 3 + 3) & ~3, x, y, tries;
    HGLOBAL mem = GlobalAlloc(GHND, sizeof(BITMAPINFOHEADER) + (size_t)stride * h);
    BITMAPINFOHEADER *bi;
    if (!mem) return FALSE;
    bi = GlobalLock(mem);
    bi->biSize = sizeof *bi;
    bi->biWidth = w;
    bi->biHeight = h;               /* bottom-up */
    bi->biPlanes = 1;
    bi->biBitCount = 24;
    bi->biSizeImage = (DWORD)stride * h;
    GdiFlush();
    for (y = 0; y < h; y++) {
        const DWORD *src = img->bits + (size_t)(h - 1 - y) * w;
        BYTE *dst = (BYTE *)(bi + 1) + (size_t)y * stride;
        for (x = 0; x < w; x++, dst += 3) {
            dst[0] = (BYTE)src[x];
            dst[1] = (BYTE)(src[x] >> 8);
            dst[2] = (BYTE)(src[x] >> 16);
        }
    }
    GlobalUnlock(mem);
    for (tries = 0; tries < 10; tries++) {      /* another app may hold it briefly */
        if (OpenClipboard(toolbar)) {
            BOOL ok = EmptyClipboard() && SetClipboardData(CF_DIB, mem);
            CloseClipboard();
            if (!ok) GlobalFree(mem);
            return ok;
        }
        Sleep(30);
    }
    GlobalFree(mem);
    return FALSE;
}

static void AskAndSave(Surface *shot)
{
    WCHAR path[MAX_PATH], dir[MAX_PATH] = L"";
    OPENFILENAMEW of = {0};
    SYSTEMTIME t;

    GetLocalTime(&t);
    swprintf(path, MAX_PATH, L"ScreenMark_%04d-%02d-%02d_%02d%02d%02d",
             t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    SHGetFolderPathW(NULL, CSIDL_MYPICTURES, NULL, 0, dir);
    of.lStructSize = sizeof of;
    of.hwndOwner = toolbar;
    of.lpstrFilter = L"PNG image (*.png)\0*.png\0JPG image (*.jpg)\0*.jpg;*.jpeg\0";
    of.lpstrFile = path;
    of.nMaxFile = MAX_PATH;
    of.lpstrInitialDir = dir;
    of.lpstrDefExt = L"png";        /* replaced by the chosen filter's extension */
    of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;

    if (GetSaveFileNameW(&of)) {
        const WCHAR *ext = wcsrchr(path, L'.');
        BOOL jpg = ext && (!_wcsicmp(ext, L".jpg") || !_wcsicmp(ext, L".jpeg"));
        if (!WriteImage(shot, path, jpg))
            MessageBoxW(toolbar, L"Could not save the image to that location.", L"ScreenMark", MB_ICONERROR);
    }
}

/* Capture the screen with the drawing, let the user pick an area, then save or copy it. */
static void SaveScreenshot(void)
{
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    HWND active = GetForegroundWindow();
    const WCHAR *error = NULL;
    Surface shot, crop;
    RECT r;
    HDC screen;
    int choice;
    BOOL cropped = FALSE, save = FALSE;

    if (busy || dragging) return;
    busy = TRUE;
    if (!SurfaceInit(&shot, screenW, screenH, FMT_RGB32)) {
        MessageBoxW(toolbar, L"Not enough memory for the screenshot.", L"ScreenMark", MB_ICONERROR);
        busy = FALSE;
        return;
    }
    ShowWindow(toolbar, SW_HIDE);
    ShowWindow(overlay, SW_HIDE);
    DwmFlush();
    Sleep(80);
    DwmFlush();
    screen = GetDC(NULL);
    if (!BitBlt(shot.dc, 0, 0, screenW, screenH, screen, screenX, screenY, SRCCOPY))
        error = L"Could not capture the screen.";
    ReleaseDC(NULL, screen);

    if (!error) {
        GdiAlphaBlend(shot.dc, 0, 0, screenW, screenH, canvas.dc, 0, 0, screenW, screenH, bf);
        choice = SelectArea(&shot, &r);
        save = choice == SEL_SAVE;
        if (choice != SEL_CANCEL) {
            cropped = SurfaceInit(&crop, r.right - r.left, r.bottom - r.top, FMT_RGB32);
            if (cropped) BitBlt(crop.dc, 0, 0, r.right - r.left, r.bottom - r.top, shot.dc, r.left, r.top, SRCCOPY);
            else error = L"Not enough memory for the screenshot.";
        }
    }
    SurfaceFree(&shot);
    ShowWindow(overlay, SW_SHOWNOACTIVATE);
    ShowWindow(toolbar, SW_SHOWNOACTIVATE);

    if (error) MessageBoxW(toolbar, error, L"ScreenMark", MB_ICONERROR);
    if (cropped) {
        if (save) AskAndSave(&crop);
        else if (!CopyToClipboard(&crop, r.right - r.left, r.bottom - r.top))
            MessageBoxW(toolbar, L"Could not copy the screenshot.", L"ScreenMark", MB_ICONERROR);
        SurfaceFree(&crop);
    }
    busy = FALSE;
    if (drawMode) SetForegroundWindow(overlay);
    else if (IsWindow(active)) SetForegroundWindow(active);
}

static void Command(int id)
{
    if (busy) return;
    if (id >= B_COLOR) { SelectColor(id - B_COLOR); return; }
    if (id <= T_ERASER) { SelectTool((Tool)id); return; }
    switch (id) {
    case B_DRAW:    SetDrawMode(!drawMode); break;
    case B_UNDO:    Undo(); break;
    case B_REDO:    Redo(); break;
    case B_CLEAR:   ClearAll(); break;
    case B_SMALLER: ChangeSize(-1); break;
    case B_BIGGER:  ChangeSize(1); break;
    case B_SAVE:    SaveScreenshot(); break;
    case B_MORE:    ShowColors(!colorsOpen); break;
    case B_EXIT:    DestroyWindow(overlay); break;
    }
}

static void KeyDown(WPARAM key)
{
    BOOL ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (ctrl) {
        if (key == 'Z') Command(shift ? B_REDO : B_UNDO);
        else if (key == 'Y') Command(B_REDO);
        else if (key == 'S') Command(B_SAVE);
        return;
    }
    if (key >= '1' && key < '1' + (WPARAM)NCOLORS) { Command(B_COLOR + (int)(key - '1')); return; }
    switch (key) {
    case 'P': Command(T_PEN); break;
    case 'H': Command(T_HIGHLIGHT); break;
    case 'R': Command(T_RECT); break;
    case 'C': Command(T_ELLIPSE); break;
    case 'A': Command(T_ARROW); break;
    case 'E': Command(T_ERASER); break;
    case VK_OEM_4: Command(B_SMALLER); break;   /* [ */
    case VK_OEM_6: Command(B_BIGGER); break;    /* ] */
    case VK_DELETE: Command(B_CLEAR); break;
    case VK_ESCAPE: if (!busy) SetDrawMode(FALSE); break;
    }
}

/* ------------------------------------------------------------------ */
/* Toolbar                                                              */
/* ------------------------------------------------------------------ */

static int toolbarW, toolbarH;

static void AddButton(int *x, int id, int w, const WCHAR *tip)
{
    Button *b = &buttons[buttonCount++];
    b->id = id;
    b->tip = tip;
    SetRect(&b->rc, PX(*x), PX(6), PX(*x + w), PX(42));
    *x += w + 2;
}

static void LayoutToolbar(void)
{
    static const WCHAR *names[] = {
        L"Red (1)", L"Orange (2)", L"Yellow (3)", L"Green (4)",
        L"Blue (5)", L"Purple (6)", L"White (7)", L"Black (8)" };
    int x = 18, i;
    buttonCount = 0;
    AddButton(&x, B_DRAW, 36, L"Drawing on/off (Ctrl+Alt+D, Esc to stop)");
    x += 8;
    AddButton(&x, T_PEN, 36, L"Pen (P)");
    AddButton(&x, T_HIGHLIGHT, 36, L"Highlighter (H)");
    AddButton(&x, T_RECT, 36, L"Rectangle (R, hold Shift for a square)");
    AddButton(&x, T_ELLIPSE, 36, L"Circle (C, hold Shift for a perfect circle)");
    AddButton(&x, T_ARROW, 36, L"Arrow (A)");
    AddButton(&x, T_ERASER, 36, L"Eraser (E)");
    x += 8;
    for (i = 0; i < (colorsOpen ? NCOLORS : NDEFAULT); i++)
        AddButton(&x, B_COLOR + COLOR_ORDER[i], 24, names[COLOR_ORDER[i]]);
    AddButton(&x, B_MORE, 24, colorsOpen ? L"Fewer colors" : L"All colors");
    x += 8;
    AddButton(&x, B_SMALLER, 28, L"Thinner ([ or mouse wheel)");
    x += 28;                        /* size preview goes here */
    AddButton(&x, B_BIGGER, 28, L"Thicker (] or mouse wheel)");
    x += 8;
    AddButton(&x, B_UNDO, 36, L"Undo (Ctrl+Z)");
    AddButton(&x, B_REDO, 36, L"Redo (Ctrl+Y)");
    AddButton(&x, B_CLEAR, 36, L"Clear everything (Delete or Ctrl+Alt+C)");
    AddButton(&x, B_SAVE, 36, L"Screenshot: select an area (Ctrl+S or Ctrl+Alt+S)");
    x += 8;
    AddButton(&x, B_EXIT, 36, L"Exit (Ctrl+Alt+Q)");
    toolbarW = PX(x + 4);
    toolbarH = PX(48);
}

static void Line(void *g, void *pen, float x1, float y1, float x2, float y2)
{
    PointF p[2] = { { x1, y1 }, { x2, y2 } };
    GdipDrawLines(g, pen, p, 2);
}

/* Icons are drawn on a 24 x 24 grid. */
static void PaintIcon(void *g, int id, DWORD argb)
{
    void *pen, *brush;
    GdipCreatePen1(argb, 2, 2, &pen);
    GdipSetPenLineCap197819(pen, 2, 2, 0);
    GdipSetPenLineJoin(pen, 2);
    GdipCreateSolidFill(argb, &brush);
    switch (id) {
    case B_DRAW: {
        PointF p[] = { {6,3}, {6,19}, {10,15}, {13,21}, {16,20}, {13,14}, {18,14} };
        GdipFillPolygon(g, brush, p, 7, 0);
        break; }
    case T_PEN: {
        PointF p[] = { {4,20}, {5,15}, {16,4}, {20,8}, {9,19}, {4,20} };
        GdipDrawLines(g, pen, p, 6);
        break; }
    case T_HIGHLIGHT: {
        PointF p[] = { {7,13}, {15,3}, {20,7}, {12,17} };
        PointF tip[] = { {6,14}, {11,18}, {5,18} };
        GdipFillPolygon(g, brush, p, 4, 0);
        GdipFillPolygon(g, brush, tip, 3, 0);
        Line(g, pen, 4, 21, 20, 21);
        break; }
    case T_RECT:    GdipDrawRectangle(g, pen, 3, 5, 18, 14); break;
    case T_ELLIPSE: GdipDrawEllipse(g, pen, 3, 3, 18, 18); break;
    case T_ARROW:
        Line(g, pen, 4, 20, 20, 4);
        Line(g, pen, 11, 4, 20, 4);
        Line(g, pen, 20, 4, 20, 13);
        break;
    case T_ERASER: {
        PointF p[] = { {3,14}, {13,4}, {20,11}, {11,20}, {8,20}, {3,14} };
        GdipDrawLines(g, pen, p, 6);
        Line(g, pen, 8, 9, 15, 16);
        Line(g, pen, 11, 20, 20, 20);
        break; }
    case B_UNDO: case B_REDO: {
        PointF arc[] = { {4,9}, {14,9}, {18,11}, {19,14}, {18,17}, {14,19}, {9,19} };
        PointF head[] = { {9,4}, {4,9}, {9,14} };
        int i;
        if (id == B_REDO) {
            for (i = 0; i < 7; i++) arc[i].X = 24 - arc[i].X;
            for (i = 0; i < 3; i++) head[i].X = 24 - head[i].X;
        }
        GdipDrawLines(g, pen, arc, 7);
        GdipDrawLines(g, pen, head, 3);
        break; }
    case B_CLEAR: {
        PointF p[] = { {6,7}, {7,21}, {17,21}, {18,7} };
        GdipDrawLines(g, pen, p, 4);
        Line(g, pen, 4, 7, 20, 7);
        Line(g, pen, 9, 3, 15, 3);
        Line(g, pen, 10, 11, 10, 17);
        Line(g, pen, 14, 11, 14, 17);
        break; }
    case B_SAVE:
        GdipDrawRectangle(g, pen, 2, 7, 20, 13);
        Line(g, pen, 8, 4, 16, 4);
        GdipDrawEllipse(g, pen, 8, 9.5f, 8, 8);
        break;
    case B_SMALLER: Line(g, pen, 6, 12, 18, 12); break;
    case B_BIGGER:
        Line(g, pen, 6, 12, 18, 12);
        Line(g, pen, 12, 6, 12, 18);
        break;
    case B_MORE: {
        float d = colorsOpen ? -4.0f : 4.0f;    /* chevron: > opens, < closes */
        PointF p[] = { {12 - d, 5}, {12 + d, 12}, {12 - d, 19} };
        GdipDrawLines(g, pen, p, 3);
        break; }
    case B_EXIT:
        Line(g, pen, 6, 6, 18, 18);
        Line(g, pen, 18, 6, 6, 18);
        break;
    }
    GdipDeleteBrush(brush);
    GdipDeletePen(pen);
}

static void FillDot(void *g, float cx, float cy, float d, DWORD argb)
{
    void *b;
    GdipCreateSolidFill(argb, &b);
    GdipFillEllipse(g, b, cx - d / 2, cy - d / 2, d, d);
    GdipDeleteBrush(b);
}

static void PaintToolbar(HDC target)
{
    Surface s;
    int i;
    if (!SurfaceInit(&s, toolbarW, toolbarH, FMT_RGB32)) return;
    GdipGraphicsClear(s.g, 0xFF24262B);
    GdipSetSmoothingMode(s.g, 4);

    for (i = 0; i < 3; i++)         /* drag handle */
        FillDot(s.g, 9 * ui, (17 + i * 7) * ui, 3 * ui, 0xFF7A7F89);

    for (i = 0; i < buttonCount; i++) {
        Button *b = &buttons[i];
        float cx = (b->rc.left + b->rc.right) / 2.0f, cy = (b->rc.top + b->rc.bottom) / 2.0f;
        BOOL active = b->id == B_DRAW ? drawMode : (b->id <= T_ERASER && drawMode && b->id == (int)tool);
        BOOL enabled = b->id == B_UNDO ? shapeCount > 0 : b->id == B_REDO ? shapeCount < shapeTotal : TRUE;

        if (b->id >= B_COLOR) {
            DWORD c = COLORS[b->id - B_COLOR];
            if (c == color) FillDot(s.g, cx, cy, 24 * ui, 0xFF5AA9FF);
            FillDot(s.g, cx, cy, 20 * ui, c == color ? 0xFF24262B : 0xFF7A7F89);
            FillDot(s.g, cx, cy, (c == color ? 16 : 18) * ui, 0xFF000000 | c);
            continue;
        }
        if (active || (b->id == hoverId && enabled)) {
            void *br;
            GdipCreateSolidFill(active ? 0xFF2F6FED : 0xFF3A3E47, &br);
            GdipFillRectangle(s.g, br, (float)b->rc.left, (float)b->rc.top,
                              (float)(b->rc.right - b->rc.left), (float)(b->rc.bottom - b->rc.top));
            GdipDeleteBrush(br);
        }
        if (b->id == B_MORE && !colorsOpen &&      /* chosen color is hidden: show it here */
            color != COLORS[COLOR_ORDER[0]] && color != COLORS[COLOR_ORDER[1]]) {
            FillDot(s.g, cx, cy, 24 * ui, 0xFF5AA9FF);
            FillDot(s.g, cx, cy, 20 * ui, 0xFF24262B);
            FillDot(s.g, cx, cy, 16 * ui, 0xFF000000 | color);
            continue;
        }
        GdipTranslateWorldTransform(s.g, cx - 10 * ui, cy - 10 * ui, 0);
        GdipScaleWorldTransform(s.g, ui * 20 / 24, ui * 20 / 24, 0);
        PaintIcon(s.g, b->id, enabled ? 0xFFF2F3F5 : 0xFF5C616B);
        GdipResetWorldTransform(s.g);

        if (b->id == B_SMALLER)     /* size preview sits right of the minus button */
            FillDot(s.g, b->rc.right + 15 * ui, cy, (3 + size) * ui, 0xFFF2F3F5);
    }
    GdiFlush();
    BitBlt(target, 0, 0, toolbarW, toolbarH, s.dc, 0, 0, SRCCOPY);
    SurfaceFree(&s);
}

static int HitButton(int x, int y)
{
    POINT p = { x, y };
    int i;
    for (i = 0; i < buttonCount; i++)
        if (PtInRect(&buttons[i].rc, p)) return buttons[i].id;
    return -1;
}

/* Called again whenever the buttons move. */
static void AddTooltips(void)
{
    static HWND tips;
    static int added;
    int i;
    for (i = 0; i < added; i++) {
        TTTOOLINFOW ti = {0};
        ti.cbSize = TTTOOLINFOW_V1_SIZE;
        ti.hwnd = toolbar;
        ti.uId = i + 1;
        SendMessageW(tips, TTM_DELTOOLW, 0, (LPARAM)&ti);
    }
    added = buttonCount;
    if (!tips) tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                0, 0, 0, 0, toolbar, NULL, inst, NULL);
    for (i = 0; i < buttonCount; i++) {
        TTTOOLINFOW ti = {0};
        ti.cbSize = TTTOOLINFOW_V1_SIZE;
        ti.uFlags = TTF_SUBCLASS;
        ti.hwnd = toolbar;
        ti.uId = i + 1;
        ti.rect = buttons[i].rc;
        ti.lpszText = (WCHAR *)buttons[i].tip;
        SendMessageW(tips, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

/* Expand or collapse the color list, keeping the toolbar on its monitor. */
static void ShowColors(BOOL open)
{
    MONITORINFO mi = { .cbSize = sizeof mi };
    RECT r;
    colorsOpen = open;
    LayoutToolbar();
    GetWindowRect(toolbar, &r);
    GetMonitorInfoW(MonitorFromWindow(toolbar, MONITOR_DEFAULTTONEAREST), &mi);
    if (r.left + toolbarW > mi.rcWork.right) r.left = max(mi.rcWork.left, mi.rcWork.right - toolbarW);
    SetWindowPos(toolbar, NULL, r.left, r.top, toolbarW, toolbarH, SWP_NOZORDER | SWP_NOACTIVATE);
    AddTooltips();
    hoverId = -1;
    InvalidateRect(toolbar, NULL, FALSE);
}

static LRESULT CALLBACK ToolbarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    int id;
    switch (msg) {
    case WM_NCHITTEST: {            /* empty areas drag the bar */
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &p);
        return HitButton(p.x, p.y) < 0 ? HTCAPTION : HTCLIENT; }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, hwnd, 0 };
        id = HitButton(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (id != hoverId) { hoverId = id; InvalidateRect(hwnd, NULL, FALSE); }
        TrackMouseEvent(&t);
        return 0; }
    case WM_MOUSELEAVE:
        hoverId = -1;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        pressedId = HitButton(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_LBUTTONUP:
        id = HitButton(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (id >= 0 && id == pressedId) { pressedId = -1; Command(id); }
        pressedId = -1;
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        PaintToolbar(BeginPaint(hwnd, &ps));
        EndPaint(hwnd, &ps);
        return 0; }
    case WM_CLOSE:
        DestroyWindow(overlay);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ------------------------------------------------------------------ */
/* Overlay                                                              */
/* ------------------------------------------------------------------ */
static LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_HOTKEY:
        if (wp == HK_TOGGLE) Command(B_DRAW);
        else if (wp == HK_SAVE) Command(B_SAVE);
        else if (wp == HK_CLEAR) Command(B_CLEAR);
        else if (wp == HK_QUIT) Command(B_EXIT);
        return 0;
    case WM_LBUTTONDOWN:
        if (drawMode && !busy && !dragging) BeginStroke(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_MOUSEMOVE:
        if (dragging) MoveStroke(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), (wp & MK_SHIFT) != 0);
        return 0;
    case WM_LBUTTONUP:
        if (dragging) ReleaseCapture();     /* ends in WM_CAPTURECHANGED */
        return 0;
    case WM_CAPTURECHANGED:
        if (dragging) EndStroke();
        return 0;
    case WM_MOUSEWHEEL:
        if (!busy && !dragging) ChangeSize(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1);
        return 0;
    case WM_KEYDOWN:
        KeyDown(wp);
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursor(NULL, IDC_CROSS));
        return TRUE;
    case WM_DISPLAYCHANGE:
        if (dragging) ReleaseCapture();
        if (!ResizeToDesktop()) DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ------------------------------------------------------------------ */
static void EnableDpiAwareness(void)
{
    typedef BOOL (WINAPI *Fn)(HANDLE);
    Fn f = (Fn)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!f || !f((HANDLE)(LONG_PTR)-4)) SetProcessDPIAware();
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE prev, LPSTR cmd, int show)
{
    GdipStartup si = { 1, NULL, FALSE, FALSE };
    ULONG_PTR gdip;
    WNDCLASSW wc = {0};
    RECT work;
    HDC dc;
    MSG msg;
    HANDLE once;
    DWORD corner = 2;               /* rounded corners on Windows 11 */
    (void)prev; (void)cmd; (void)show;

    once = CreateMutexW(NULL, FALSE, L"ScreenMark_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        /* already open: just bring its toolbar back to the top */
        HWND bar = FindWindowW(L"ScreenMarkToolbar", NULL);
        if (bar) SetWindowPos(bar, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return 0;
    }
    EnableDpiAwareness();
    inst = hInst;
    InitCommonControls();
    if (GdiplusStartup(&gdip, &si, NULL)) return 1;

    dc = GetDC(NULL);
    ui = GetDeviceCaps(dc, LOGPIXELSX) / 96.0f;
    ReleaseDC(NULL, dc);

    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpfnWndProc = OverlayProc;
    wc.lpszClassName = L"ScreenMarkOverlay";
    RegisterClassW(&wc);
    wc.lpfnWndProc = ToolbarProc;
    wc.lpszClassName = L"ScreenMarkToolbar";
    wc.style = CS_DBLCLKS;
    RegisterClassW(&wc);

    colorsOpen = TRUE;              /* measure at full width, start collapsed */
    LayoutToolbar();
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    if (toolbarW > work.right - work.left) {        /* small screen: shrink to fit */
        ui *= (float)(work.right - work.left) / toolbarW;
    }
    colorsOpen = FALSE;
    LayoutToolbar();

    overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                              L"ScreenMarkOverlay", L"ScreenMark overlay", WS_POPUP,
                              0, 0, 1, 1, NULL, NULL, hInst, NULL);
    /* Owned by the overlay, so Windows always keeps the toolbar above it. */
    toolbar = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                              L"ScreenMarkToolbar", L"ScreenMark", WS_POPUP,
                              (work.left + work.right - toolbarW) / 2, work.top + PX(12),
                              toolbarW, toolbarH, overlay, NULL, hInst, NULL);
    if (!overlay || !toolbar || !ResizeToDesktop()) {
        MessageBoxW(NULL, L"ScreenMark could not start.", L"ScreenMark", MB_ICONERROR);
        return 1;
    }
    DwmSetWindowAttribute(toolbar, 33, &corner, sizeof corner);
    AddTooltips();
    ShowWindow(overlay, SW_SHOWNOACTIVATE);
    ShowWindow(toolbar, SW_SHOWNOACTIVATE);

    if (!RegisterHotKey(overlay, HK_TOGGLE, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'D'))
        MessageBoxW(toolbar, L"Ctrl+Alt+D is used by another program.\nUse the first toolbar button to start drawing.",
                    L"ScreenMark", MB_ICONWARNING);
    RegisterHotKey(overlay, HK_SAVE, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'S');
    RegisterHotKey(overlay, HK_CLEAR, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'C');
    RegisterHotKey(overlay, HK_QUIT, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'Q');

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    SurfaceFree(&canvas);
    SurfaceFree(&frame);
    while (shapeTotal > 0) free(shapes[--shapeTotal].pts);
    free(shapes);
    GdiplusShutdown(gdip);
    CloseHandle(once);
    return 0;
}
