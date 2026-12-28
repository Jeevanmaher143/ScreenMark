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
#include <wctype.h>

/* ------------------------------------------------------------------ */
/* GDI+ flat API (declared here because gdiplus.h targets C++)          */
/* ------------------------------------------------------------------ */
typedef struct { float X, Y; } PointF;
typedef struct { float X, Y, W, H; } RectF;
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
int WINAPI GdipDrawPolygon(void *g, void *pen, const PointF *pts, int n);
int WINAPI GdipFillPolygon(void *g, void *brush, const PointF *pts, int n, int mode);
int WINAPI GdipCreateFontFamilyFromName(const WCHAR *name, void *fonts, void **family);
int WINAPI GdipDeleteFontFamily(void *family);
int WINAPI GdipCreateFont(void *family, float em, int style, int unit, void **font);
int WINAPI GdipDeleteFont(void *font);
int WINAPI GdipSetTextRenderingHint(void *g, int hint);
int WINAPI GdipDrawString(void *g, const WCHAR *s, int n, void *font, const RectF *box, void *format, void *brush);
int WINAPI GdipMeasureString(void *g, const WCHAR *s, int n, void *font, const RectF *box, void *format,
                             RectF *used, int *chars, int *lines);
int WINAPI GdipSaveImageToFile(void *img, const WCHAR *file, const CLSID *enc, const EncParams *p);

#define FMT_PARGB 0x000E200B
#define FMT_RGB32 0x00022009

/* ------------------------------------------------------------------ */
/* State                                                                */
/* ------------------------------------------------------------------ */
typedef enum { T_PEN, T_HIGHLIGHT, T_RECT, T_ELLIPSE, T_ARROW, T_ERASER, T_SELECT,
               T_TEXT, T_NOTE,
               T_CLEAR, T_POLY, T_LINE } Tool;      /* this row has no toolbar button */

typedef struct {
    Tool tool;
    DWORD color;    /* 0xRRGGBB */
    float size;
    int opacity;    /* percent, highlighter only */
    PointF *pts;
    int n, cap;
    WCHAR *text;    /* text and notes only; pts holds two corners of the box */
    int replaces;   /* 0, or 1 + index of the older shape this one replaces */
} Shape;

typedef struct {    /* 32-bit surface usable from both GDI and GDI+ */
    HDC dc;
    HBITMAP bmp, old;
    DWORD *bits;
    void *image, *g;
} Surface;

enum { HK_TOGGLE = 1, HK_SAVE, HK_CLEAR, HK_QUIT };
enum { B_DRAW = 100, B_UNDO, B_REDO, B_CLEAR, B_SMALLER, B_BIGGER, B_SAVE, B_EXIT, B_MORE, B_SLIDER, B_OPACITY, B_AUTO, B_COLOR = 200 };

static const DWORD COLORS[] = { 0xFF3B30, 0xFF9500, 0xFFE600, 0x34C759, 0x0A84FF, 0xAF52DE, 0xFFFFFF, 0x000000 };
#define NCOLORS ((int)(sizeof COLORS / sizeof *COLORS))
/* Toolbar order: the first two (black, red) always show, the rest when expanded. */
static const int COLOR_ORDER[NCOLORS] = { 7, 0, 1, 2, 3, 4, 5, 6 };
#define NDEFAULT 2
#define IS_SLIDER(id) ((id) == B_SLIDER || (id) == B_OPACITY)
#define MINSIZE 1
#define MAXSIZE 60
#define MINOPACITY 10
#define MAXOPACITY 90

typedef struct { int id; RECT rc; const WCHAR *tip; } Button;

static HINSTANCE inst;
static HWND overlay, toolbar, previousWindow;
static int screenX, screenY, screenW, screenH;
static Surface canvas, frame;       /* finished shapes / what is on screen */

static Shape *shapes;
static int shapeCount, shapeTotal, shapeCap;  /* [count,total) can be redone */

static Tool tool = T_PEN;
static DWORD color = 0xFF3B30;
/* Thickness in real screen pixels, remembered per tool (same order as Tool). */
static int sizes[] = { 4, 22, 4, 4, 4, 26, 1, 24, 18, 1, 1, 1 };
static int opacity = 40;            /* highlighter opacity in percent */
static BOOL opacityOpen;            /* opacity slider is in the toolbar */
static BOOL drawMode, dragging, busy, colorsOpen, autoShape = TRUE;
static int selected = -1;           /* shape showing handles, or -1 */
static int editing = -1;            /* handle being dragged, or -1 */
#define MOUSE_BUSY (dragging || editing >= 0)
#define IS_TEXT(t) ((t) == T_TEXT || (t) == T_NOTE)

static struct {                     /* open while the user types */
    HWND hwnd, edit;
    Tool type;
    int index;                      /* shape being changed, or -1 for a new one */
    DWORD color;
    int size, x, y, w, minH;
    HFONT font;
    HBRUSH paper;
} editor;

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

/* Notes use a pale version of their color as paper. */
static DWORD NotePaper(DWORD c)
{
    DWORD r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    return (255 - (255 - r) * 35 / 100) << 16 | (255 - (255 - g) * 35 / 100) << 8 | (255 - (255 - b) * 35 / 100);
}

static void *TextFont(const Shape *s)
{
    void *family = NULL, *font = NULL;
    GdipCreateFontFamilyFromName(L"Segoe UI", NULL, &family);
    GdipCreateFont(family, s->size, 0, 2, &font);
    GdipDeleteFontFamily(family);
    return font;
}

static RectF MeasureText(const Shape *s, float width)
{
    RectF box = { 0, 0, width, 100000 }, used = { 0, 0, 0, 0 };
    void *font = TextFont(s);
    GdipSetTextRenderingHint(canvas.g, 4);
    GdipMeasureString(canvas.g, s->text, -1, font, &box, NULL, &used, NULL, NULL);
    GdipDeleteFont(font);
    return used;
}

/* Set the box height from the text; "tight" also trims the width. */
static void FitText(Shape *s, BOOL tight)
{
    RectF used = MeasureText(s, s->pts[1].X - s->pts[0].X);
    if (tight) s->pts[1].X = s->pts[0].X + min(s->pts[1].X - s->pts[0].X, ceilf(used.W + s->size * 0.2f));
    s->pts[1].Y = s->pts[0].Y + ceilf(MeasureText(s, s->pts[1].X - s->pts[0].X).H) + 1;
}

static void DrawTextShape(void *g, const Shape *s)
{
    RectF box = { s->pts[0].X, s->pts[0].Y, s->pts[1].X - s->pts[0].X, s->pts[1].Y - s->pts[0].Y };
    void *brush = NULL, *pen = NULL, *font = TextFont(s);
    DWORD ink = s->color;
    GdipSetCompositingMode(g, 0);
    GdipSetSmoothingMode(g, 4);
    GdipSetTextRenderingHint(g, 4);
    if (s->tool == T_NOTE) {
        GdipCreateSolidFill(0xFF000000 | NotePaper(s->color), &brush);
        GdipFillRectangle(g, brush, box.X, box.Y, box.W, box.H);
        GdipDeleteBrush(brush);
        GdipCreatePen1(0x50000000, 1, 2, &pen);
        GdipDrawRectangle(g, pen, box.X, box.Y, box.W, box.H);
        GdipDeletePen(pen);
        box.X += 10 * ui; box.Y += 10 * ui;
        box.W = max(1, box.W - 20 * ui); box.H = max(1, box.H - 20 * ui);
        ink = 0x202020;
    }
    GdipCreateSolidFill(0xFF000000 | ink, &brush);
    GdipDrawString(g, s->text, -1, font, &box, NULL, brush);
    GdipDeleteBrush(brush);
    GdipDeleteFont(font);
}

static void DrawShape(void *g, const Shape *s)
{
    void *pen = NULL, *brush = NULL;
    float w = StrokeWidth(s), x, y, cx, cy;
    DWORD argb = s->color | (s->tool == T_HIGHLIGHT ? (DWORD)(s->opacity * 255 / 100) << 24 : 0xFF000000);

    if (s->tool == T_CLEAR) { GdipGraphicsClear(g, 0); return; }
    if (s->n < 1) return;
    if (IS_TEXT(s->tool)) { DrawTextShape(g, s); return; }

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
    } else if (s->tool == T_POLY) {
        GdipSetPenLineJoin(pen, 2);
        GdipDrawPolygon(g, pen, s->pts, s->n);
    } else if (s->tool == T_LINE) {
        GdipSetPenLineCap197819(pen, 2, 2, 0);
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

static void DrawSelection(void *g);
static void RefreshToolbar(void);

/* Index of the newest version of shape i. */
static int Resolve(int i)
{
    int k;
    for (k = shapeCount - 1; k > i; k--) if (shapes[k].replaces == i + 1) return k;
    return i;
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

    GdipSetClipRectI(frame.g, r.left, r.top, r.right - r.left, r.bottom - r.top, 0);
    if (dragging) DrawShape(frame.g, &shapes[shapeCount]);
    DrawSelection(frame.g);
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
    for (i = first; i < shapeCount; i++)
        if (!shapes[i].replaces && !(editor.hwnd && editor.index == i)) DrawShape(canvas.g, &shapes[Resolve(i)]);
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
    while (shapeTotal > shapeCount) {
        shapeTotal--;
        free(shapes[shapeTotal].pts);
        free(shapes[shapeTotal].text);
    }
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
    s->size = (float)sizes[t];
    s->opacity = opacity;
    return s;
}

static void Undo(void)
{
    if (!MOUSE_BUSY && shapeCount > 0) { shapeCount--; if (tool != T_SELECT) selected = -1; RenderAll(); RefreshToolbar(); }
}

static void Redo(void)
{
    if (!MOUSE_BUSY && shapeCount < shapeTotal) { shapeCount++; RenderAll(); RefreshToolbar(); }
}

static void ClearAll(void)
{
    if (MOUSE_BUSY || !shapeCount || shapes[shapeCount - 1].tool == T_CLEAR) return;
    if (!NewShape(T_CLEAR)) return;
    selected = -1;
    shapeTotal = ++shapeCount;
    RenderAll();
    RefreshToolbar();
}

static void GrowRect(RECT *r, PointF p, float pad)
{
    r->left = min(r->left, (LONG)(p.X - pad));
    r->top = min(r->top, (LONG)(p.Y - pad));
    r->right = max(r->right, (LONG)(p.X + pad) + 1);
    r->bottom = max(r->bottom, (LONG)(p.Y + pad) + 1);
}

static const RECT EMPTY = { 0x7FFFFFF, 0x7FFFFFF, -0x7FFFFFF, -0x7FFFFFF };

static BOOL BeginEdit(int x, int y);
static void OpenEditor(int index, int x, int y);
static void CloseEditor(void);
static void StyleEditor(void);
static RECT MonitorArea(int x, int y);

static void BeginStroke(int x, int y)
{
    RECT r = EMPTY;
    Shape *s;
    if (BeginEdit(x, y)) return;
    if (selected >= 0) { selected = -1; Present(NULL); }
    if (IS_TEXT(tool)) { OpenEditor(-1, x, y); return; }
    s = NewShape(tool);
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

/* ------------------------------------------------------------------ */
/* Auto shape: turn a rough pencil stroke into a clean shape            */
/* ------------------------------------------------------------------ */
#define RN 64                       /* points used for matching */
#define MATCH 0.70f                 /* minimum match: 70% */
#define MIN_AUTO 40                 /* smaller strokes are left alone (handwriting) */

static float Dist(PointF a, PointF b)
{
    float dx = a.X - b.X, dy = a.Y - b.Y;
    return sqrtf(dx * dx + dy * dy);
}

static float SegDist(PointF p, PointF a, PointF b)
{
    float dx = b.X - a.X, dy = b.Y - a.Y, len = dx * dx + dy * dy;
    float t = len > 0 ? ((p.X - a.X) * dx + (p.Y - a.Y) * dy) / len : 0;
    PointF q;
    t = max(0, min(1, t));
    q.X = a.X + t * dx;
    q.Y = a.Y + t * dy;
    return Dist(p, q);
}

static void Bounds(const PointF *p, int n, float *l, float *t, float *r, float *b)
{
    int i;
    *l = *r = p[0].X;
    *t = *b = p[0].Y;
    for (i = 1; i < n; i++) {
        *l = min(*l, p[i].X); *r = max(*r, p[i].X);
        *t = min(*t, p[i].Y); *b = max(*b, p[i].Y);
    }
}

/* RN points evenly spaced along the stroke; returns its length. */
static float Resample(const PointF *p, int n, PointF *out)
{
    float total = 0, done = 0;
    int i, k = 0;
    for (i = 1; i < n; i++) total += Dist(p[i - 1], p[i]);
    for (i = 1; i < n && k < RN; i++) {
        float d = Dist(p[i - 1], p[i]);
        while (k < RN && d > 0 && total * k / (RN - 1) <= done + d) {
            float t = (total * k / (RN - 1) - done) / d;
            out[k].X = p[i - 1].X + t * (p[i].X - p[i - 1].X);
            out[k].Y = p[i - 1].Y + t * (p[i].Y - p[i - 1].Y);
            k++;
        }
        done += d;
    }
    while (k < RN) out[k++] = p[n - 1];
    return total;
}

static float EllipseMatch(const PointF *p, float length)
{
    float l, t, r, b, rx, ry, around, off = 0;
    int i;
    Bounds(p, RN, &l, &t, &r, &b);
    rx = (r - l) / 2;
    ry = (b - t) / 2;
    if (min(rx, ry) < max(rx, ry) * 0.15f) return 0;
    around = 3.14159f * (3 * (rx + ry) - sqrtf((3 * rx + ry) * (rx + 3 * ry)));
    if (length < around * 0.75f || length > around * 1.4f) return 0;
    for (i = 0; i < RN; i++) {
        float x = (p[i].X - l - rx) / rx, y = (p[i].Y - t - ry) / ry;
        off += fabsf(sqrtf(x * x + y * y) - 1);
    }
    return 1 - 3 * off / RN;
}

static float PolygonMatch(const PointF *p, float length, float diag, const PointF *v, int m)
{
    float around = 0, off = 0;
    int i, k;
    for (i = 0; i < m; i++) {
        PointF a = v[(i + m - 1) % m], b = v[i], c = v[(i + 1) % m];
        float ab = Dist(a, b), bc = Dist(b, c), angle;
        if (ab < diag * 0.12f || bc < diag * 0.12f) return 0;
        angle = ((a.X - b.X) * (c.X - b.X) + (a.Y - b.Y) * (c.Y - b.Y)) / (ab * bc);
        if (angle > 0.94f || angle < -0.87f) return 0;      /* not a corner (20 to 150 degrees) */
        around += bc;
    }
    if (length < around * 0.7f || length > around * 1.35f) return 0;
    for (i = 0; i < RN; i++) {
        float best = 1e9f;
        for (k = 0; k < m; k++) best = min(best, SegDist(p[i], v[k], v[(k + 1) % m]));
        off += best;
    }
    return 1 - 12 * off / RN / diag;
}

/* Drop the least important corners until "want" are left. */
static int ReduceCorners(PointF *v, int m, int want)
{
    while (m > want) {
        int i, drop = 0;
        float least = 1e30f;
        for (i = 0; i < m; i++) {
            PointF a = v[(i + m - 1) % m], b = v[i], c = v[(i + 1) % m];
            float area = fabsf((b.X - a.X) * (c.Y - a.Y) - (c.X - a.X) * (b.Y - a.Y));
            if (area < least) { least = area; drop = i; }
        }
        memmove(v + drop, v + drop + 1, (m - drop - 1) * sizeof *v);
        m--;
    }
    return m;
}

/* Returns the number of points in out (0 = no match) and the shape type. */
static int Recognize(const PointF *pts, int n, PointF *out, Tool *type)
{
    PointF p[RN], quad[RN], tri[4];
    float l, t, r, b, w, h, diag, length, gap, dev = 0, e, q3, q4;
    int i;

    if (n < 3) return 0;
    Bounds(pts, n, &l, &t, &r, &b);
    w = r - l;
    h = b - t;
    diag = sqrtf(w * w + h * h);
    if (diag < MIN_AUTO) return 0;
    length = Resample(pts, n, p);
    gap = Dist(p[0], p[RN - 1]);

    /* straight line */
    for (i = 0; i < RN; i++) dev = max(dev, SegDist(p[i], p[0], p[RN - 1]));
    if (gap > length * 0.92f && dev < gap * 0.07f) {
        out[0] = p[0];
        out[1] = p[RN - 1];
        if (h < w * 0.07f) out[0].Y = out[1].Y = (p[0].Y + p[RN - 1].Y) / 2;
        else if (w < h * 0.07f) out[0].X = out[1].X = (p[0].X + p[RN - 1].X) / 2;
        *type = T_LINE;
        return 2;
    }

    if (gap > length * 0.2f) return 0;      /* everything else must be closed */
    memcpy(quad, p, sizeof p);
    ReduceCorners(quad, RN, 4);
    memcpy(tri, quad, sizeof tri);
    ReduceCorners(tri, 4, 3);
    e = EllipseMatch(p, length);
    q4 = PolygonMatch(p, length, diag, quad, 4);
    q3 = PolygonMatch(p, length, diag, tri, 3);
    if (max(e, max(q3, q4)) < MATCH) return 0;

    if (e >= q3 && e >= q4) {
        float cx = (l + r) / 2, cy = (t + b) / 2;
        if (fabsf(w - h) < max(w, h) * 0.2f) w = h = (w + h) / 2;   /* nearly round: circle */
        out[0].X = cx - w / 2; out[0].Y = cy - h / 2;
        out[1].X = cx + w / 2; out[1].Y = cy + h / 2;
        *type = T_ELLIPSE;
        return 2;
    }
    if (q3 >= q4 - 0.05f) {
        for (i = 0; i < 3; i++) {           /* level an almost flat side */
            PointF *a = &tri[i], *c = &tri[(i + 1) % 3];
            if (fabsf(a->Y - c->Y) < fabsf(a->X - c->X) * 0.18f) { a->Y = c->Y = (a->Y + c->Y) / 2; break; }
        }
        memcpy(out, tri, 3 * sizeof *out);
        *type = T_POLY;
        return 3;
    }
    for (i = 0; i < 4; i++) {
        float dx = fabsf(quad[i].X - quad[(i + 1) % 4].X), dy = fabsf(quad[i].Y - quad[(i + 1) % 4].Y);
        if (min(dx, dy) > max(dx, dy) * 0.27f) break;       /* side tilted more than 15 degrees */
    }
    if (i < 4) {
        memcpy(out, quad, 4 * sizeof *out);
        *type = T_POLY;
        return 4;
    }
    {
        float cx = 0, cy = 0, ax = 0, ay = 0;
        for (i = 0; i < 4; i++) { cx += quad[i].X / 4; cy += quad[i].Y / 4; }
        for (i = 0; i < 4; i++) { ax += fabsf(quad[i].X - cx) / 4; ay += fabsf(quad[i].Y - cy) / 4; }
        if (fabsf(ax - ay) < max(ax, ay) * 0.12f) ax = ay = (ax + ay) / 2;      /* square */
        out[0].X = cx - ax; out[0].Y = cy - ay;
        out[1].X = cx + ax; out[1].Y = cy + ay;
        *type = T_RECT;
        return 2;
    }
}

/* ------------------------------------------------------------------ */
/* Selecting, moving and resizing finished shapes                       */
/* An edit is a new list entry that replaces an older one, so it can    */
/* be undone like any other action.                                     */
/* ------------------------------------------------------------------ */
enum { H_MOVE = 8, H_START, H_END };        /* 0-7: box handles, clockwise from top left */
static const int HX[8] = { -1, 0, 1, 1, 1, 0, -1, -1 }, HY[8] = { -1, -1, -1, 0, 1, 1, 1, 0 };
static int editSource, editEntry;
static BOOL editOpens;              /* a click without dragging opens the text */
static PointF editFrom;

static BOOL HasSelection(void)
{
    int i;
    if (selected < 0 || selected >= shapeCount) return FALSE;
    for (i = selected; i < shapeCount; i++) if (shapes[i].tool == T_CLEAR) return FALSE;
    return shapes[Resolve(selected)].n > 0;
}

static float HalfLine(const Shape *s) { return IS_TEXT(s->tool) ? 0 : s->size / 2; }

static BOOL HasEnds(const Shape *s) { return s->tool == T_LINE || s->tool == T_ARROW; }

/* Center of a handle; box handles sit a little outside the shape. */
static PointF HandlePos(const Shape *s, int k)
{
    float l, t, r, b, pad = HalfLine(s) + 8 * ui;
    PointF p;
    if (k >= H_START) return s->pts[k - H_START];
    Bounds(s->pts, s->n, &l, &t, &r, &b);
    p.X = (l + r) / 2 + HX[k] * ((r - l) / 2 + pad);
    p.Y = (t + b) / 2 + HY[k] * ((b - t) / 2 + pad);
    return p;
}

static int HitHandle(float x, float y)
{
    const Shape *s;
    int k, last;
    if (!HasSelection()) return -1;
    s = &shapes[Resolve(selected)];
    k = HasEnds(s) ? H_START : 0;
    last = HasEnds(s) ? H_END : 7;
    for (; k <= last; k++) {
        PointF p = HandlePos(s, k);
        if (fabsf(p.X - x) <= 7 * ui && fabsf(p.Y - y) <= 7 * ui) return k;
    }
    return -1;
}

static void DrawSelection(void *g)
{
    const Shape *s;
    void *pen, *white, *blue;
    float d = 9 * ui;
    int k, last;
    if (!drawMode || dragging || editor.hwnd || !HasSelection()) return;
    s = &shapes[Resolve(selected)];
    GdipSetSmoothingMode(g, 4);
    GdipCreatePen1(0xFF5AA9FF, ui, 2, &pen);
    GdipCreateSolidFill(0xFFFFFFFF, &white);
    GdipCreateSolidFill(0xFF2F6FED, &blue);
    k = HasEnds(s) ? H_START : 0;
    last = HasEnds(s) ? H_END : 7;
    if (!k) {
        PointF a = HandlePos(s, 0), b = HandlePos(s, 4);
        GdipDrawRectangle(g, pen, a.X, a.Y, b.X - a.X, b.Y - a.Y);
    }
    for (; k <= last; k++) {
        PointF p = HandlePos(s, k);
        GdipFillEllipse(g, blue, p.X - d / 2 - ui, p.Y - d / 2 - ui, d + 2 * ui, d + 2 * ui);
        GdipFillEllipse(g, white, p.X - d / 2 + ui, p.Y - d / 2 + ui, d - 2 * ui, d - 2 * ui);
    }
    GdipDeleteBrush(blue);
    GdipDeleteBrush(white);
    GdipDeletePen(pen);
}

/* Distance from a point to the visible line of a shape. */
static float ShapeDist(const Shape *s, PointF p)
{
    float best = 1e9f, l, t, r, b;
    int i;
    if (s->n == 1) return Dist(p, s->pts[0]);
    Bounds(s->pts, s->n, &l, &t, &r, &b);
    if (IS_TEXT(s->tool) && p.X >= l && p.X <= r && p.Y >= t && p.Y <= b) return 0;
    if (s->tool == T_RECT || s->tool == T_ELLIPSE || IS_TEXT(s->tool)) {
        PointF prev = { l, t }, c;
        int sides = s->tool == T_ELLIPSE ? 48 : 4;
        if (sides == 48) { prev.X = r; prev.Y = (t + b) / 2; }
        for (i = 1; i <= sides; i++) {
            if (sides == 4) {
                c.X = i == 1 || i == 2 ? r : l;
                c.Y = i == 2 || i == 3 ? b : t;
            } else {
                c.X = (l + r) / 2 + cosf(i * 6.28319f / 48) * (r - l) / 2;
                c.Y = (t + b) / 2 + sinf(i * 6.28319f / 48) * (b - t) / 2;
            }
            best = min(best, SegDist(p, prev, c));
            prev = c;
        }
        return best;
    }
    for (i = 1; i < s->n; i++) best = min(best, SegDist(p, s->pts[i - 1], s->pts[i]));
    if (s->tool == T_POLY) best = min(best, SegDist(p, s->pts[s->n - 1], s->pts[0]));
    return best;
}

/* Topmost shape whose line is under the point, else one that surrounds it. */
static int FindShape(PointF p)
{
    int pass, i;
    for (pass = 0; pass < 2; pass++)
        for (i = shapeCount - 1; i >= 0 && shapes[i].tool != T_CLEAR; i--) {
            const Shape *s;
            float l, t, r, b;
            if (shapes[i].replaces || shapes[i].tool == T_ERASER) continue;
            s = &shapes[Resolve(i)];
            if (s->n < 1) continue;
            if (!pass) {
                if (ShapeDist(s, p) <= HalfLine(s) + 6 * ui) return i;
            } else if (s->tool == T_RECT || s->tool == T_ELLIPSE || s->tool == T_POLY) {
                Bounds(s->pts, s->n, &l, &t, &r, &b);
                if (p.X >= l && p.X <= r && p.Y >= t && p.Y <= b) return i;
            }
        }
    return -1;
}

/* Add an entry that replaces the selected shape with a copy of itself. */
static Shape *CloneSelected(void)
{
    Shape src, *s;
    PointF *pts;
    if (!HasSelection()) return NULL;
    src = shapes[Resolve(selected)];
    pts = malloc(src.n * sizeof *pts);
    if (!pts) return NULL;
    memcpy(pts, src.pts, src.n * sizeof *pts);
    s = NewShape(src.tool);
    if (!s) { free(pts); return NULL; }
    s->color = src.color;
    s->size = src.size;
    s->opacity = src.opacity;
    s->pts = pts;
    s->n = s->cap = src.n;
    s->text = src.text ? _wcsdup(src.text) : NULL;
    if (src.text && !s->text) { free(pts); memset(s, 0, sizeof *s); return NULL; }
    s->replaces = selected + 1;
    shapeTotal = ++shapeCount;
    return s;
}

/* Shape that a drag starting at p would move, or -1. With the Select tool or
   Ctrl held that is any shape; otherwise only the line of the one showing handles,
   so it stays possible to draw inside or across shapes. */
static int MoveTarget(PointF p)
{
    if (tool == T_SELECT || GetKeyState(VK_CONTROL) < 0) return FindShape(p);
    if (IS_TEXT(tool)) {            /* these tools can grab any text or note */
        int i = FindShape(p);
        if (i >= 0 && IS_TEXT(shapes[i].tool)) return i;
    }
    if (HasSelection()) {
        const Shape *s = &shapes[Resolve(selected)];
        if (ShapeDist(s, p) <= HalfLine(s) + 6 * ui) return selected;
    }
    return -1;
}

/* Returns TRUE when the click grabbed a handle or was used for selecting. */
static BOOL BeginEdit(int x, int y)
{
    PointF p = { (float)x, (float)y };
    int k = HitHandle(p.X, p.Y);
    if (k < 0) {
        int hit = MoveTarget(p);
        if (hit >= 0) k = H_MOVE;
        editOpens = hit >= 0 && IS_TEXT(shapes[hit].tool) && (IS_TEXT(tool) || hit == selected);
        if (hit >= 0 || tool == T_SELECT) {
            selected = hit;
            Present(NULL);
            RefreshToolbar();
        }
    }
    if (k < 0) return tool == T_SELECT;
    editing = k;
    editSource = Resolve(selected);
    editEntry = -1;
    editFrom = p;
    SetCapture(overlay);
    return TRUE;
}

static void MoveEdit(int x, int y)
{
    const Shape *src;
    Shape *s;
    float dx = x - editFrom.X, dy = y - editFrom.Y, l, t, r, b;
    int i;

    if (editEntry < 0) {
        if (fabsf(dx) < 3 && fabsf(dy) < 3) return;     /* just a click */
        if (!CloneSelected()) return;
        editEntry = shapeCount - 1;
    }
    src = &shapes[editSource];
    s = &shapes[editEntry];
    if (editing == H_MOVE) {
        for (i = 0; i < s->n; i++) { s->pts[i].X = src->pts[i].X + dx; s->pts[i].Y = src->pts[i].Y + dy; }
    } else if (editing >= H_START) {
        i = editing - H_START;
        s->pts[i].X = src->pts[i].X + dx;
        s->pts[i].Y = src->pts[i].Y + dy;
    } else {
        int hx = HX[editing], hy = HY[editing];
        float w, h, sx = 1, sy = 1, ax, ay;
        Bounds(src->pts, src->n, &l, &t, &r, &b);
        w = r - l;
        h = b - t;
        if (hx && hy) {             /* corners keep the proportions */
            float len = max(1, w * w + h * h);
            sx = sy = max(8 / max(1, max(w, h)), 1 + (hx * dx * w + hy * dy * h) / len);
        } else if (hx) {
            if (w >= 1) sx = max(4, w + hx * dx) / w;
        } else if (h >= 1) {
            sy = max(4, h + hy * dy) / h;
        }
        if (s->tool == T_TEXT && !hx) sy = 1;   /* text height follows its width */
        if (s->tool == T_TEXT && hx && hy) {
            sx = sy = max(sx, 8 / src->size);
            s->size = src->size * sx;
        }
        ax = hx < 0 ? r : l;        /* the opposite side stays where it is */
        ay = hy < 0 ? b : t;
        for (i = 0; i < s->n; i++) {
            s->pts[i].X = ax + (src->pts[i].X - ax) * sx;
            s->pts[i].Y = ay + (src->pts[i].Y - ay) * sy;
        }
        if (s->tool == T_TEXT && !hy) {         /* side handle: wrap to the new width */
            if (s->pts[1].X - s->pts[0].X < s->size * 2) {
                if (hx < 0) s->pts[0].X = s->pts[1].X - s->size * 2;
                else s->pts[1].X = s->pts[0].X + s->size * 2;
            }
            FitText(s, FALSE);
        }
    }
    RenderAll();
}

static void EndEdit(void)
{
    BOOL open = editing == H_MOVE && editEntry < 0 && editOpens;
    editing = -1;
    if (open) { OpenEditor(selected, 0, 0); return; }
    RefreshToolbar();
}

/* Thickness shown in the toolbar: the current tool's, or the selected shape's. */
static int CurrentSize(void)
{
    if (editor.hwnd) return editor.size;
    if (tool != T_SELECT) return sizes[tool];
    return HasSelection() ? (int)shapes[Resolve(selected)].size : 0;
}

static void SetSize(int v)
{
    static int entry = -1;          /* one slider drag = one undo step */
    BOOL text = editor.hwnd || IS_TEXT(tool) ||
                (tool == T_SELECT && HasSelection() && IS_TEXT(shapes[Resolve(selected)].tool));
    v = max(text ? 8 : MINSIZE, min(MAXSIZE, v));       /* smaller letters are unreadable */
    if (editor.hwnd) {
        editor.size = v;
        if (IS_TEXT(tool)) sizes[tool] = v;
        StyleEditor();
    } else if (tool != T_SELECT) {
        sizes[tool] = v;
    } else if (HasSelection() && v != CurrentSize()) {
        if (entry < 0 || entry != shapeCount - 1 || shapeTotal != shapeCount ||
            shapes[entry].replaces != selected + 1) {
            if (!CloneSelected()) return;
            entry = shapeCount - 1;
        }
        if (shapes[entry].tool == T_TEXT) {
            Shape *s = &shapes[entry];
            s->pts[1].X = s->pts[0].X + (s->pts[1].X - s->pts[0].X) * v / s->size;
            s->size = (float)v;
            FitText(s, FALSE);
        }
        shapes[entry].size = (float)v;
        RenderAll();
    }
    RefreshToolbar();
}

/* Is the highlighter (or a selected highlighter mark) being adjusted? */
static BOOL OpacityShown(void)
{
    return tool == T_HIGHLIGHT ||
           (tool == T_SELECT && HasSelection() && shapes[Resolve(selected)].tool == T_HIGHLIGHT);
}

static int CurrentOpacity(void)
{
    return tool == T_SELECT && HasSelection() ? shapes[Resolve(selected)].opacity : opacity;
}

static void SetOpacity(int v)
{
    static int entry = -1;          /* one slider drag = one undo step */
    if (!OpacityShown()) return;
    v = max(MINOPACITY, min(MAXOPACITY, v));
    if (tool == T_HIGHLIGHT) {
        opacity = v;
    } else if (v != CurrentOpacity()) {
        if (entry < 0 || entry != shapeCount - 1 || shapeTotal != shapeCount ||
            shapes[entry].replaces != selected + 1) {
            if (!CloneSelected()) return;
            entry = shapeCount - 1;
        }
        shapes[entry].opacity = v;
        RenderAll();
    }
    RefreshToolbar();
}

static void DeleteSelected(void)
{
    Shape *s = CloneSelected();
    if (!s) return;
    s->n = 0;
    selected = -1;
    RenderAll();
    RefreshToolbar();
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
        if (shape) selected = shapeCount - 1;
        if (s->tool == T_PEN && autoShape) {
            PointF pts[4];
            Tool type;
            int i, n = Recognize(s->pts, s->n, pts, &type);
            if (n) {                /* the original stroke comes back with Undo */
                selected = shapeCount - 1;
                s = CloneSelected();
                if (s) {
                    s->tool = type;
                    s->n = 0;       /* clone has room for at least 3 points */
                    for (i = 0; i < n; i++) if (!AddPoint(s, pts[i].X, pts[i].Y)) break;
                    RenderAll();
                } else selected = -1;
            }
        }
    }
    Present(NULL);
    RefreshToolbar();
}

/* ------------------------------------------------------------------ */
/* Text and notes: typed in a small edit window, then drawn as a shape  */
/* ------------------------------------------------------------------ */
#define EDIT_DONE (WM_APP + 1)
#define NOTE_PAD (10 * ui)

static WNDPROC plainEdit;

static COLORREF ToRef(DWORD c) { return RGB((c >> 16) & 255, (c >> 8) & 255, c & 255); }

static DWORD EditorPaper(void)
{
    if (editor.type == T_NOTE) return NotePaper(editor.color);
    /* Text: this color is made transparent. The caret inverts what is under it,
       so using the opposite of the text color gives a caret in the text color. */
    return ~editor.color & 0xFFFFFF;
}

/* Grow the window with the text. */
static void GrowEditor(void)
{
    RECT m = MonitorArea(editor.x, editor.y);
    int pad = editor.type == T_NOTE ? PX(10) : PX(5);
    int lines = (int)SendMessageW(editor.edit, EM_GETLINECOUNT, 0, 0), h;
    TEXTMETRICW tm;
    HDC dc = GetDC(editor.edit);
    HGDIOBJ old = SelectObject(dc, editor.font);
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(editor.edit, dc);
    h = max(editor.minH, lines * tm.tmHeight + 2 * pad + 4);
    h = min(h, m.bottom - m.top - PX(20));
    if (editor.y + h > m.bottom) editor.y = m.bottom - h;
    SetWindowPos(editor.hwnd, NULL, editor.x + screenX, editor.y + screenY, editor.w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    MoveWindow(editor.edit, pad, pad, editor.w - 2 * pad, h - 2 * pad, TRUE);
    InvalidateRect(editor.hwnd, NULL, TRUE);
}

/* Apply the current color and size to the open editor. */
static void StyleEditor(void)
{
    HFONT old = editor.font;
    HBRUSH oldPaper = editor.paper;
    editor.font = CreateFontW(-editor.size, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                              /* soft edges would mix with the transparent color */
                              editor.type == T_TEXT ? NONANTIALIASED_QUALITY : CLEARTYPE_QUALITY, 0, L"Segoe UI");
    editor.paper = CreateSolidBrush(ToRef(EditorPaper()));
    if (editor.type == T_TEXT) SetLayeredWindowAttributes(editor.hwnd, ToRef(EditorPaper()), 0, LWA_COLORKEY);
    SendMessageW(editor.edit, WM_SETFONT, (WPARAM)editor.font, TRUE);
    if (old) DeleteObject(old);
    if (oldPaper) DeleteObject(oldPaper);
    GrowEditor();
}

/* Store the typed text as a shape (or as a new version of the edited one). */
static void CloseEditor(void)
{
    HWND hwnd = editor.hwnd;
    WCHAR *text;
    RECT r;
    Shape *s = NULL;
    int len, i;
    BOOL blank = TRUE;

    if (!hwnd) return;
    len = GetWindowTextLengthW(editor.edit);
    text = calloc(len + 1, sizeof *text);
    if (text) GetWindowTextW(editor.edit, text, len + 1);
    for (i = 0; text && i < len; i++) if (!iswspace(text[i])) blank = FALSE;
    GetWindowRect(hwnd, &r);
    editor.hwnd = NULL;             /* from here on nobody uses the editor */

    if (editor.index >= 0) {
        const Shape *was;
        selected = editor.index;
        was = HasSelection() ? &shapes[Resolve(selected)] : NULL;
        if (was && text && (wcscmp(was->text, text) || was->color != editor.color || (int)was->size != editor.size))
            s = CloneSelected();
        if (s && blank) { s->n = 0; selected = -1; }
    } else if (!blank) {
        s = NewShape(editor.type);
        if (s && AddPoint(s, (float)editor.x, (float)editor.y) &&
            AddPoint(s, (float)(editor.x + editor.w), (float)(editor.y + r.bottom - r.top))) {
            shapeTotal = ++shapeCount;
            selected = shapeCount - 1;
        } else s = NULL;
    }
    if (s) {
        free(s->text);
        s->text = text;
        text = NULL;
        s->color = editor.color;
        s->size = (float)editor.size;
        if (!blank) {
            if (s->tool == T_TEXT) {
                s->pts[1].X = max(s->pts[1].X, s->pts[0].X + editor.w);
                FitText(s, TRUE);
            } else {                /* a note is never shorter than its text */
                float h = MeasureText(s, s->pts[1].X - s->pts[0].X - 2 * NOTE_PAD).H + 2 * NOTE_PAD;
                s->pts[1].Y = max(s->pts[1].Y, s->pts[0].Y + h);
            }
        }
    }
    free(text);
    DestroyWindow(hwnd);
    DeleteObject(editor.font);
    DeleteObject(editor.paper);
    memset(&editor, 0, sizeof editor);
    RenderAll();
    if (drawMode) { SetForegroundWindow(overlay); SetFocus(overlay); }
    RefreshToolbar();
}

static LRESULT CALLBACK EditKeys(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    BOOL ctrl = GetKeyState(VK_CONTROL) < 0;
    if (msg == WM_KEYDOWN && (wp == VK_ESCAPE || (wp == VK_RETURN && ctrl))) {
        PostMessageW(GetParent(hwnd), EDIT_DONE, 0, 0);
        return 0;
    }
    if (msg == WM_KEYDOWN && wp == 'A' && ctrl) { SendMessageW(hwnd, EM_SETSEL, 0, -1); return 0; }
    if (msg == WM_CHAR && (wp == 27 || wp == 1 || (wp == 10 && ctrl))) return 0;
    return CallWindowProcW(plainEdit, hwnd, msg, wp, lp);
}

static LRESULT CALLBACK EditorProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE && editor.hwnd) GrowEditor();
        return 0;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, editor.type == T_NOTE ? RGB(32, 32, 32) : ToRef(editor.color));
        SetBkColor((HDC)wp, ToRef(EditorPaper()));
        return (LRESULT)editor.paper;
    case WM_ERASEBKGND: {
        RECT r;
        HBRUSH blue = CreateSolidBrush(RGB(47, 111, 237));
        GetClientRect(hwnd, &r);
        FillRect((HDC)wp, &r, blue);
        InflateRect(&r, -PX(2), -PX(2));
        FillRect((HDC)wp, &r, editor.paper ? editor.paper : GetStockObject(WHITE_BRUSH));
        DeleteObject(blue);
        return 1; }
    case WM_SETFOCUS:
        SetFocus(editor.edit);
        return 0;
    case EDIT_DONE:
    case WM_CLOSE:
        CloseEditor();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* index -1 = new text at x,y; otherwise change an existing text or note. */
static void OpenEditor(int index, int x, int y)
{
    WNDCLASSW wc = {0};
    RECT m = MonitorArea(x, y);
    const WCHAR *text = L"";

    CloseEditor();
    memset(&editor, 0, sizeof editor);
    editor.index = index;
    if (index >= 0) {
        const Shape *s = &shapes[Resolve(index)];
        editor.type = s->tool;
        editor.color = s->color;
        editor.size = (int)s->size;
        editor.x = (int)s->pts[0].X;
        editor.y = (int)s->pts[0].Y;
        editor.w = max((int)(s->pts[1].X - s->pts[0].X), PX(s->tool == T_NOTE ? 80 : 240));
        editor.minH = s->tool == T_NOTE ? (int)(s->pts[1].Y - s->pts[0].Y) : 0;
        text = s->text;
    } else {
        editor.type = tool;
        editor.color = tool == T_NOTE ? 0xFFE600 : color;
        editor.size = sizes[tool];
        editor.w = PX(tool == T_NOTE ? 260 : 360);
        editor.minH = tool == T_NOTE ? PX(170) : 0;
        editor.x = max(m.left, min(x, m.right - editor.w));
        editor.y = y;
    }
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpfnWndProc = EditorProc;
    wc.lpszClassName = L"ScreenMarkEditor";
    RegisterClassW(&wc);            /* fails harmlessly after the first time */
    editor.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | (editor.type == T_TEXT ? WS_EX_LAYERED : 0),
                                  L"ScreenMarkEditor", L"ScreenMark text",
                                  WS_POPUP | WS_CLIPCHILDREN, editor.x + screenX, editor.y + screenY,
                                  editor.w, PX(40), overlay, NULL, inst, NULL);
    if (!editor.hwnd) return;
    editor.edit = CreateWindowExW(0, L"EDIT", text, WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                                  0, 0, 10, 10, editor.hwnd, NULL, inst, NULL);
    plainEdit = (WNDPROC)SetWindowLongPtrW(editor.edit, GWLP_WNDPROC, (LONG_PTR)EditKeys);
    StyleEditor();
    RenderAll();                    /* hides the old version of the text */
    SendMessageW(editor.edit, EM_SETSEL, wcslen(text), wcslen(text));
    ShowWindow(editor.hwnd, SW_SHOW);
    SetForegroundWindow(editor.hwnd);
    SetFocus(editor.edit);
    RefreshToolbar();
}

/* ------------------------------------------------------------------ */
/* Actions                                                              */
/* ------------------------------------------------------------------ */
static void SetDrawMode(BOOL on)
{
    LONG_PTR ex = GetWindowLongPtr(overlay, GWL_EXSTYLE);
    if (MOUSE_BUSY) ReleaseCapture();
    CloseEditor();
    if (on && !drawMode) previousWindow = GetForegroundWindow();
    drawMode = on;
    SetWindowLongPtr(overlay, GWL_EXSTYLE, on ? ex & ~(LONG_PTR)WS_EX_TRANSPARENT : ex | WS_EX_TRANSPARENT);
    SetWindowPos(overlay, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(toolbar, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Present(NULL);
    if (on) SetForegroundWindow(overlay);
    else if (GetForegroundWindow() == overlay && IsWindow(previousWindow)) SetForegroundWindow(previousWindow);
    RefreshToolbar();
}

static void SelectTool(Tool t)
{
    if (MOUSE_BUSY) return;
    tool = t;
    if (t != T_SELECT && selected >= 0) { selected = -1; Present(NULL); }
    if (!drawMode) SetDrawMode(TRUE);
    RefreshToolbar();
}

static void ShowColors(BOOL open);

static void SelectColor(int i)
{
    if (editor.hwnd) {              /* color of the text being typed, or of the note paper */
        editor.color = COLORS[i];
        if (editor.type == T_TEXT) color = COLORS[i];
        StyleEditor();
        if (colorsOpen) ShowColors(FALSE);
        RefreshToolbar();
        return;
    }
    color = COLORS[i];
    if (tool == T_ERASER) tool = T_PEN;
    if (tool == T_SELECT) {         /* recolor the selected shape */
        Shape *s = CloneSelected();
        if (s) { s->color = color; RenderAll(); }
    }
    if (colorsOpen) ShowColors(FALSE);
    RefreshToolbar();
}

static void ChangeSize(int d)
{
    if (!MOUSE_BUSY) SetSize(CurrentSize() + d);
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

    if (busy || MOUSE_BUSY) return;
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
    if (busy || editing >= 0) return;
    /* anything but styling finishes the text being typed */
    if (editor.hwnd && id < B_COLOR && id != B_SMALLER && id != B_BIGGER && id != B_MORE && !IS_SLIDER(id)) CloseEditor();
    if (id >= B_COLOR) { SelectColor(id - B_COLOR); return; }
    if (id <= T_NOTE) { SelectTool((Tool)id); return; }
    switch (id) {
    case B_DRAW:    SetDrawMode(!drawMode); break;
    case B_UNDO:    Undo(); break;
    case B_REDO:    Redo(); break;
    case B_CLEAR:   ClearAll(); break;
    case B_SMALLER: ChangeSize(-1); break;
    case B_BIGGER:  ChangeSize(1); break;
    case B_SAVE:    SaveScreenshot(); break;
    case B_AUTO:    autoShape = !autoShape; RefreshToolbar(); break;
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
    case 'V': Command(T_SELECT); break;
    case 'T': Command(T_TEXT); break;
    case 'N': Command(T_NOTE); break;
    case 'S': Command(B_AUTO); break;
    case VK_OEM_4: Command(B_SMALLER); break;   /* [ */
    case VK_OEM_6: Command(B_BIGGER); break;    /* ] */
    case VK_DELETE:
        if (tool != T_SELECT) Command(B_CLEAR);
        else if (!busy && !MOUSE_BUSY) DeleteSelected();
        break;
    case VK_ESCAPE: if (!busy) SetDrawMode(FALSE); break;
    }
}

/* ------------------------------------------------------------------ */
/* Toolbar                                                              */
/* ------------------------------------------------------------------ */

#define BAR_H 32                    /* toolbar height, button and icon size at 100% scaling */
#define BTN 25
#define ICON 15
#define LOGO 24
#define LOGO_X 16                   /* right of the drag handle */

static int toolbarW, toolbarH;
static int dividers[8], dividerCount;

static void AddButton(int *x, int id, int w, const WCHAR *tip)
{
    Button *b = &buttons[buttonCount++];
    b->id = id;
    b->tip = tip;
    SetRect(&b->rc, PX(*x), PX((BAR_H - BTN) / 2), PX(*x + w), PX((BAR_H + BTN) / 2));
    *x += w + 2;
}

/* Thin line between groups of buttons. */
static void AddDivider(int *x)
{
    dividers[dividerCount++] = *x + 3;
    *x += 8;
}

static void LayoutToolbar(void)
{
    static const WCHAR *names[] = {
        L"Red (1)", L"Orange (2)", L"Yellow (3)", L"Green (4)",
        L"Blue (5)", L"Purple (6)", L"White (7)", L"Black (8)" };
    int x = LOGO_X + LOGO + 6, i;
    buttonCount = dividerCount = 0;
    AddButton(&x, B_DRAW, BTN, L"Drawing on/off (Ctrl+Alt+D, Esc to stop)");
    AddDivider(&x);
    AddButton(&x, T_PEN, BTN, L"Pen (P)");
    AddButton(&x, T_HIGHLIGHT, BTN, L"Highlighter (H)");
    AddButton(&x, T_RECT, BTN, L"Rectangle (R, hold Shift for a square)");
    AddButton(&x, T_ELLIPSE, BTN, L"Circle (C, hold Shift for a perfect circle)");
    AddButton(&x, T_ARROW, BTN, L"Arrow (A)");
    AddButton(&x, T_TEXT, BTN, L"Text: click anywhere and type (T)");
    AddButton(&x, T_NOTE, BTN, L"Note: a small notepad (N)");
    AddButton(&x, T_ERASER, BTN, L"Eraser (E)");
    AddButton(&x, T_SELECT, BTN, L"Select: move, resize, recolor or delete a shape (V)");
    AddButton(&x, B_AUTO, BTN, L"Auto shape on/off: rough pencil shapes become clean ones (S)");
    AddDivider(&x);
    for (i = 0; i < (colorsOpen ? NCOLORS : NDEFAULT); i++)
        AddButton(&x, B_COLOR + COLOR_ORDER[i], 18, names[COLOR_ORDER[i]]);
    AddButton(&x, B_MORE, 18, colorsOpen ? L"Fewer colors" : L"All colors");
    AddDivider(&x);
    AddButton(&x, B_SMALLER, 20, L"Thinner ([ or mouse wheel)");
    AddButton(&x, B_SLIDER, 64, L"Thickness: drag to adjust");
    AddButton(&x, B_BIGGER, 20, L"Thicker (] or mouse wheel)");
    x += 38;                        /* "12 px" goes here */
    opacityOpen = OpacityShown();
    if (opacityOpen) {
        AddButton(&x, B_OPACITY, 64, L"Highlighter opacity: drag to adjust (Shift + mouse wheel)");
        x += 34;                    /* "40%" goes here */
    }
    AddDivider(&x);
    AddButton(&x, B_UNDO, BTN, L"Undo (Ctrl+Z)");
    AddButton(&x, B_REDO, BTN, L"Redo (Ctrl+Y)");
    AddButton(&x, B_CLEAR, BTN, L"Clear everything (Delete or Ctrl+Alt+C)");
    AddButton(&x, B_SAVE, BTN, L"Screenshot: select an area (Ctrl+S or Ctrl+Alt+S)");
    AddDivider(&x);
    AddButton(&x, B_EXIT, BTN, L"Exit (Ctrl+Alt+Q)");
    toolbarW = PX(x + 4);
    toolbarH = PX(BAR_H);
}

static void Line(void *g, void *pen, float x1, float y1, float x2, float y2)
{
    PointF p[2] = { { x1, y1 }, { x2, y2 } };
    GdipDrawLines(g, pen, p, 2);
}

/* Icon from the Windows icon font, or 0 when it is drawn by PaintIcon. */
static WCHAR IconGlyph(int id)
{
    switch (id) {
    case T_PEN:       return 0xE70F;
    case T_HIGHLIGHT: return 0xE7E6;
    case T_ERASER:    return 0xE75C;
    case T_NOTE:      return 0xE70B;
    case B_UNDO:      return 0xE7A7;
    case B_REDO:      return 0xE7A6;
    case B_CLEAR:     return 0xE74D;
    case B_SAVE:      return 0xE722;
    case B_EXIT:      return 0xE8BB;
    case B_SMALLER:   return 0xE738;
    case B_BIGGER:    return 0xE710;
    case B_MORE:      return colorsOpen ? 0xE76B : 0xE76C;
    }
    return 0;
}

/* Windows 11 has "Segoe Fluent Icons", Windows 10 "Segoe MDL2 Assets" (same codes). */
static HFONT IconFont(HDC dc, int px)
{
    static const WCHAR *names[] = { L"Segoe Fluent Icons", L"Segoe MDL2 Assets" };
    WCHAR face[LF_FACESIZE];
    int i;
    for (i = 0; i < 2; i++) {
        HFONT f = CreateFontW(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, names[i]);
        HGDIOBJ old = SelectObject(dc, f);
        GetTextFaceW(dc, LF_FACESIZE, face);
        SelectObject(dc, old);
        if (!_wcsicmp(face, names[i])) return f;
        DeleteObject(f);
    }
    return NULL;
}

/* Filled rectangle with rounded corners. */
static void FillRound(void *g, const RECT *r, float radius, DWORD argb)
{
    void *pen, *brush;
    float x = r->left + radius, y = r->top + radius;
    float w = r->right - r->left - 2 * radius, h = r->bottom - r->top - 2 * radius;
    GdipCreateSolidFill(argb, &brush);
    GdipCreatePen1(argb, 2 * radius, 2, &pen);
    GdipSetPenLineJoin(pen, 2);
    GdipDrawRectangle(g, pen, x, y, w, h);
    GdipFillRectangle(g, brush, x, y, w, h);
    GdipDeletePen(pen);
    GdipDeleteBrush(brush);
}

/* Icons are drawn on a 24 x 24 grid. */
static void PaintIcon(void *g, int id, DWORD argb)
{
    void *pen, *brush;
    GdipCreatePen1(argb, 1.7f, 2, &pen);      /* same weight as the icon font */
    GdipSetPenLineCap197819(pen, 2, 2, 0);
    GdipSetPenLineJoin(pen, 2);
    GdipCreateSolidFill(argb, &brush);
    switch (id) {
    case B_DRAW: {
        PointF p[] = { {6,3}, {6,19}, {10.2f,15.2f}, {12.8f,21}, {15.4f,19.8f}, {12.8f,14.2f}, {18.4f,14.2f}, {6,3} };
        GdipDrawLines(g, pen, p, 8);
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
    case T_SELECT: {
        int i;
        GdipDrawRectangle(g, pen, 4.5f, 4.5f, 15, 15);
        for (i = 0; i < 4; i++) GdipFillEllipse(g, brush, i & 1 ? 16.5f : 1.5f, i & 2 ? 16.5f : 1.5f, 6, 6);
        break; }
    case T_TEXT:
        Line(g, pen, 5, 5, 19, 5);
        Line(g, pen, 12, 5, 12, 20);
        Line(g, pen, 5, 5, 5, 8);
        Line(g, pen, 19, 5, 19, 8);
        break;
    case T_NOTE: {
        PointF p[] = { {4,3}, {20,3}, {20,15}, {14,21}, {4,21}, {4,3} };
        PointF fold[] = { {20,15}, {14,15}, {14,21} };
        GdipDrawLines(g, pen, p, 6);
        GdipDrawLines(g, pen, fold, 3);
        Line(g, pen, 8, 8, 16, 8);
        Line(g, pen, 8, 12, 14, 12);
        break; }
    case B_AUTO: {
        PointF p[] = { {9,3}, {16,14}, {2,14}, {9,3} };
        GdipDrawLines(g, pen, p, 4);
        GdipDrawEllipse(g, pen, 11, 10, 11, 11);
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

/* A value such as "12 px", drawn to the right of a button. */
static void DrawValue(HDC dc, const Button *b, int width, const WCHAR *text)
{
    RECT r = { b->rc.right, b->rc.top, b->rc.right + PX(width), b->rc.bottom };
    HFONT font = CreateFontW(-PX(12), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                             ANTIALIASED_QUALITY, 0, L"Segoe UI");
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, RGB(242, 243, 245));
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old);
    DeleteObject(font);
    GdiFlush();
}

static void PaintToolbar(HDC target)
{
    Surface s;
    HFONT icons;
    HICON logo;
    int i;
    if (!SurfaceInit(&s, toolbarW, toolbarH, FMT_RGB32)) return;
    GdipGraphicsClear(s.g, 0xFF24262B);
    GdipSetSmoothingMode(s.g, 4);

    icons = IconFont(s.dc, PX(ICON - 1));

    for (i = 0; i < 6; i++)         /* drag handle */
        FillDot(s.g, (6 + i % 2 * 4) * ui, (BAR_H / 2 - 5 + i / 2 * 5) * ui, 2 * ui, 0xFF7A7F89);
    GdiFlush();
    logo = LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, PX(LOGO), PX(LOGO), 0);
    if (logo) {
        DrawIconEx(s.dc, PX(LOGO_X), (toolbarH - PX(LOGO)) / 2, logo, PX(LOGO), PX(LOGO), 0, NULL, DI_NORMAL);
        DestroyIcon(logo);
        GdiFlush();
    }
    for (i = 0; i < dividerCount; i++) {
        RECT line = { PX(dividers[i]), PX(8), PX(dividers[i]) + 1, PX(BAR_H - 8) };
        void *br;
        GdipCreateSolidFill(0xFF454A54, &br);
        GdipFillRectangle(s.g, br, (float)line.left, (float)line.top, 1, (float)(line.bottom - line.top));
        GdipDeleteBrush(br);
    }

    for (i = 0; i < buttonCount; i++) {
        Button *b = &buttons[i];
        float cx = (b->rc.left + b->rc.right) / 2.0f, cy = (b->rc.top + b->rc.bottom) / 2.0f;
        BOOL active = b->id == B_DRAW ? drawMode : b->id == B_AUTO ? autoShape : (b->id <= T_NOTE && drawMode && b->id == (int)tool);
        BOOL toggle = b->id == B_DRAW || b->id == B_AUTO;       /* on/off, not a tool */
        WCHAR glyph = icons ? IconGlyph(b->id) : 0;
        DWORD ink;
        BOOL enabled = b->id == B_UNDO ? shapeCount > 0 : b->id == B_REDO ? shapeCount < shapeTotal : TRUE;

        if (b->id >= B_COLOR) {
            DWORD c = COLORS[b->id - B_COLOR];
            if (c == color) FillDot(s.g, cx, cy, 18 * ui, 0xFF5AA9FF);
            FillDot(s.g, cx, cy, 15 * ui, c == color ? 0xFF24262B : 0xFF7A7F89);
            FillDot(s.g, cx, cy, (c == color ? 11 : 13) * ui, 0xFF000000 | c);
            continue;
        }
        if (IS_SLIDER(b->id)) {
            float left = b->rc.left + PX(8), width = b->rc.right - PX(8) - left;
            float at = b->id == B_OPACITY
                ? width * (CurrentOpacity() - MINOPACITY) / (MAXOPACITY - MINOPACITY)
                : width * (max(MINSIZE, CurrentSize()) - MINSIZE) / (MAXSIZE - MINSIZE);
            void *br;
            GdipCreateSolidFill(0xFF5C616B, &br);
            GdipFillRectangle(s.g, br, left, cy - 1.5f * ui, width, 3 * ui);
            GdipDeleteBrush(br);
            GdipCreateSolidFill(0xFF2F6FED, &br);
            GdipFillRectangle(s.g, br, left, cy - 1.5f * ui, at, 3 * ui);
            GdipDeleteBrush(br);
            FillDot(s.g, left + at, cy, (hoverId == b->id ? 13 : 11) * ui, 0xFFF2F3F5);
            if (b->id == B_OPACITY) {
                WCHAR text[16];
                swprintf(text, 16, L"%d%%", CurrentOpacity());
                DrawValue(s.dc, b, 34, text);
            }
            continue;
        }
        if (active || (b->id == hoverId && enabled)) {
            FillRound(s.g, &b->rc, 5 * ui, active && !toggle ? 0xFF2F6FED : active ? 0xFF2C3B57 : 0xFF3A3E47);
        }
        if (b->id == B_MORE && !colorsOpen &&      /* chosen color is hidden: show it here */
            color != COLORS[COLOR_ORDER[0]] && color != COLORS[COLOR_ORDER[1]]) {
            FillDot(s.g, cx, cy, 18 * ui, 0xFF5AA9FF);
            FillDot(s.g, cx, cy, 15 * ui, 0xFF24262B);
            FillDot(s.g, cx, cy, 11 * ui, 0xFF000000 | color);
            continue;
        }
        ink = !enabled ? 0x5C616B : active && toggle ? 0x7DB4FF : 0xF2F3F5;
        if (glyph) {
            BOOL small = b->id == B_MORE || b->id == B_SMALLER || b->id == B_BIGGER || b->id == B_EXIT;
            HFONT tiny = small ? IconFont(s.dc, PX(ICON - 5)) : NULL;
            HGDIOBJ old = SelectObject(s.dc, tiny ? tiny : icons);
            RECT r = b->rc;
            SetTextColor(s.dc, ToRef(ink));
            SetBkMode(s.dc, TRANSPARENT);
            DrawTextW(s.dc, &glyph, 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(s.dc, old);
            if (tiny) DeleteObject(tiny);
            GdiFlush();
        } else {
            GdipTranslateWorldTransform(s.g, cx - ICON * ui / 2, cy - ICON * ui / 2, 0);
            GdipScaleWorldTransform(s.g, ui * ICON / 24, ui * ICON / 24, 0);
            PaintIcon(s.g, b->id, 0xFF000000 | ink);
            GdipResetWorldTransform(s.g);
        }

        if (b->id == B_BIGGER) {    /* thickness value sits right of the plus button */
            WCHAR text[16];
            if (CurrentSize()) swprintf(text, 16, L"%d px", CurrentSize());
            else wcscpy(text, L"- px");         /* Select tool with nothing selected */
            DrawValue(s.dc, b, 38, text);
        }
    }
    GdiFlush();
    if (icons) DeleteObject(icons);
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

/* Redraw the toolbar, first adding or removing the opacity slider if needed. */
static void RefreshToolbar(void)
{
    if (OpacityShown() != opacityOpen) ShowColors(colorsOpen);
    else InvalidateRect(toolbar, NULL, FALSE);
}

/* Set the thickness or opacity from a mouse position on its slider. */
static void SlideTo(int id, int x)
{
    int i;
    for (i = 0; i < buttonCount; i++)
        if (buttons[i].id == id) {
            int left = buttons[i].rc.left + PX(8), width = buttons[i].rc.right - PX(8) - left;
            int pos = max(0, min(width, x - left));
            if (id == B_OPACITY) SetOpacity(MINOPACITY + (pos * (MAXOPACITY - MINOPACITY) + width / 2) / width);
            else SetSize(MINSIZE + (pos * (MAXSIZE - MINSIZE) + width / 2) / width);
            break;
        }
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
        if (IS_SLIDER(pressedId) && GetCapture() == hwnd) { SlideTo(pressedId, GET_X_LPARAM(lp)); return 0; }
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
        if (IS_SLIDER(pressedId) && !busy) {
            SetCapture(hwnd);
            SlideTo(pressedId, GET_X_LPARAM(lp));
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (!busy) ChangeSize(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1);
        return 0;
    case WM_CAPTURECHANGED:
        pressedId = -1;
        return 0;
    case WM_LBUTTONUP:
        if (IS_SLIDER(pressedId)) {
            pressedId = -1;
            if (GetCapture() == hwnd) ReleaseCapture();
            return 0;
        }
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
        if (editor.hwnd) {
            /* Clicks fall through the transparent text box: pass them on to it.
               A click outside finishes typing. */
            POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            RECT r;
            ClientToScreen(hwnd, &p);
            GetWindowRect(editor.hwnd, &r);
            if (PtInRect(&r, p)) {
                ScreenToClient(editor.edit, &p);
                SetFocus(editor.edit);
                PostMessageW(editor.edit, WM_LBUTTONDOWN, wp, MAKELPARAM(p.x, p.y));
            } else CloseEditor();
        }
        else if (drawMode && !busy && !MOUSE_BUSY) BeginStroke(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_MOUSEMOVE:
        if (dragging) MoveStroke(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), (wp & MK_SHIFT) != 0);
        else if (editing >= 0) MoveEdit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_LBUTTONUP:
        if (MOUSE_BUSY) ReleaseCapture();   /* ends in WM_CAPTURECHANGED */
        return 0;
    case WM_CAPTURECHANGED:
        if (dragging) EndStroke();
        if (editing >= 0) EndEdit();
        return 0;
    case WM_MOUSEWHEEL:
        if (busy) return 0;
        if ((wp & MK_SHIFT) && OpacityShown()) {
            if (!MOUSE_BUSY) SetOpacity(CurrentOpacity() + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 5 : -5));
        } else ChangeSize(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1);
        return 0;
    case WM_KEYDOWN:
        KeyDown(wp);
        return 0;
    case WM_SETCURSOR: {
        POINT p;
        int k;
        LPCWSTR id = tool == T_SELECT ? IDC_ARROW : tool == T_TEXT ? IDC_IBEAM : IDC_CROSS;
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        k = HitHandle((float)p.x, (float)p.y);
        if (k < 0) {
            PointF at = { (float)p.x, (float)p.y };
            if (MoveTarget(at) >= 0) id = IDC_SIZEALL;
        }
        if (k >= H_START) id = IDC_SIZEALL;
        else if (k >= 0) id = k % 4 == 0 ? IDC_SIZENWSE : k % 4 == 1 ? IDC_SIZENS : k % 4 == 2 ? IDC_SIZENESW : IDC_SIZEWE;
        SetCursor(LoadCursorW(NULL, id));
        return TRUE; }
    case WM_DISPLAYCHANGE:
        if (MOUSE_BUSY) ReleaseCapture();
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
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.lpfnWndProc = OverlayProc;
    wc.lpszClassName = L"ScreenMarkOverlay";
    RegisterClassW(&wc);
    wc.lpfnWndProc = ToolbarProc;
    wc.lpszClassName = L"ScreenMarkToolbar";
    wc.style = CS_DBLCLKS;
    RegisterClassW(&wc);

    colorsOpen = TRUE;              /* measure at full width, start collapsed */
    tool = T_HIGHLIGHT;
    LayoutToolbar();
    tool = T_PEN;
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
    while (shapeTotal > 0) {
        shapeTotal--;
        free(shapes[shapeTotal].pts);
        free(shapes[shapeTotal].text);
    }
    free(shapes);
    GdiplusShutdown(gdip);
    CloseHandle(once);
    return 0;
}
