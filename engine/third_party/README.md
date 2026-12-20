# Third-party code (viewer only)

| Library | Version | License | Used for |
|---|---|---|---|
| Dear ImGui | v1.91.5 | MIT (`imgui/LICENSE.txt`) | immediate-mode UI |
| ImPlot | master @ 72de278 (2026-10-25) | MIT (`implot/LICENSE`) | charts |
| GLFW | 3.4 (macOS Cocoa + Linux X11 sources) | zlib (`glfw/LICENSE.md`) | window and OpenGL context; built only if no system GLFW is found |
| stb_image_write | master | public domain / MIT (in the header) | `--screenshot` PNG output |

Only the files the viewer needs are kept. The engine itself (`include/`, `src/`) has no dependencies.
