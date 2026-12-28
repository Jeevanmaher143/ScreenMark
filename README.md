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
| 1 - 8 | Colors (the toolbar shows black and red; > shows all) |
| [ ] or mouse wheel | Pen size |
| Ctrl+Z / Ctrl+Y | Undo / Redo |
| Delete | Clear |
| Ctrl+S | Save screenshot |
| Esc | Stop drawing (marks stay visible) |

For a screenshot, drag over the area you want (a single click takes the whole monitor), then choose **Save** (Enter), **Copy** (Ctrl+C) or **Delete** (Delete or Esc). Drag again to pick a different area.
