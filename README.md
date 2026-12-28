<img src="logo.png" width="96" alt="ScreenMark logo">

# ScreenMark

Draw on top of any Windows application. Written in C (Win32 + GDI+).

## Build and run

Needs gcc (MinGW-w64), either on PATH or in `C:\w64devkit`.

- VS Code: `Ctrl+Shift+B` builds; **Terminal > Run Task > Run ScreenMark** builds and runs.
- Terminal: `.\build.bat`, then `.\ScreenMark.exe`

## Open with Ctrl+Shift+S

Create a desktop shortcut to `ScreenMark.exe`, open its Properties, click **Shortcut key** and press Ctrl+Shift+S.

## Shortcuts

| Works anywhere | |
|---|---|
| Ctrl+Alt+D | Drawing on / off |
| Ctrl+Alt+S | Save screenshot (PNG or JPG) |
| Ctrl+Alt+C | Clear |
| Ctrl+Alt+Q | Exit |

| While drawing | |
|---|---|
| P / H / E | Pen / Highlighter / Eraser |
| R / C / A | Rectangle / Circle / Arrow (Shift = square or perfect circle) |
| T / N | Text / Note: click to type; Esc or a click outside finishes. Click it again to edit, drag to move |
| V | Select a shape: drag to move, drag a handle to resize, Delete to remove it |
| Drag the line of a new shape | Move it |
| Ctrl + drag any shape | Move it, with any tool |
| S | Auto shape on / off |
| 1 - 8 | Colors (the toolbar shows black and red; > shows all) |
| Slider, [ ] or mouse wheel | Thickness, 1 - 60 px (each tool keeps its own) |
| Second slider or Shift + mouse wheel | Highlighter opacity, 10 - 90% |
| Ctrl+Z / Ctrl+Y | Undo / Redo |
| Delete | Clear (with Select: remove the selected shape) |
| Ctrl+S | Save screenshot |
| Esc | Stop drawing (marks stay visible) |

For a screenshot, drag over the area you want (a single click takes the whole monitor), then choose **Save** (Enter), **Copy** (Ctrl+C) or **Delete** (Delete or Esc). Drag again to pick a different area.

## Auto shape

A rough pencil circle, ellipse, rectangle, triangle, four-sided shape or straight line that matches by at least 70% becomes a clean shape. Undo brings the original stroke back. Strokes smaller than 40 px are left alone. Drag the handles that appear to resize: corners keep the proportions, sides stretch.
