#!/bin/bash
# Live demo: the engine replays a captured day at a chosen pace, the viewer shows the L3 book,
# trades, depth and per-stage latency. Two processes connected by shared memory.
#   1. decompress the demo days (once): 2025-03-27, 04-07 and 04-10, 08:30-09:00 CT
#   2. build the live engine (build/live) and the viewer (build/viewer)
#   3. start the engine in the background, open the viewer; closing the viewer stops both
# Run from Terminal:  bash "<this folder>/run_live.sh"   [--book hash|baseline|flat|pool]
set -e
cd "$(dirname "$0")"
PY="../../.venv.nosync/bin/python"
[ -x "$PY" ] || PY=python3
BOOK=hash
[ "$1" = "--book" ] && [ -n "$2" ] && BOOK="$2"

echo ">> preparing data"
for d in 20250327 20250407 20250410; do
  RAW=../data.nosync/raw/$d
  FILES=""
  for t in 133000 134000 135000; do [ -f "$RAW/ch310_$t.slim.zst" ] && FILES="$FILES $RAW/ch310_$t.slim.zst"; done
  [ -n "$FILES" ] && "$PY" tools/prep_slim.py $FILES --out ../data.nosync/slim/$d
done

mkdir -p build/third_party
CXX=${CXX:-clang++}
CC=${CC:-clang}
echo ">> building engine"
$CXX -std=c++20 -O2 -DNDEBUG -Iinclude src/live.cpp -o build/live

echo ">> building viewer"
TP=third_party
INC="-DGLFW_INCLUDE_NONE -Iinclude -I$TP/imgui -I$TP/imgui/backends -I$TP/implot -I$TP/glfw/include -I$TP/stb"
OBJ=build/third_party
for f in $TP/imgui/imgui.cpp $TP/imgui/imgui_draw.cpp $TP/imgui/imgui_tables.cpp $TP/imgui/imgui_widgets.cpp \
         $TP/imgui/backends/imgui_impl_glfw.cpp $TP/imgui/backends/imgui_impl_opengl3.cpp \
         $TP/implot/implot.cpp $TP/implot/implot_items.cpp; do
  o=$OBJ/$(basename "$f" .cpp).o
  [ -f "$o" ] || $CXX -std=c++17 -O2 -w $INC -c "$f" -o "$o"
done

# GLFW: the copy in third_party (built once), or the system's if that fails
GLFW_LIBS=""
build_glfw() {
  local G=$TP/glfw/src out=$OBJ/glfw
  mkdir -p $out
  local common="context.c init.c input.c monitor.c platform.c vulkan.c window.c egl_context.c osmesa_context.c
                null_init.c null_monitor.c null_window.c null_joystick.c posix_module.c posix_thread.c"
  if [ "$(uname)" = "Darwin" ]; then
    for f in $common cocoa_time.c; do [ -f $out/${f%.*}.o ] || $CC -O2 -w -D_GLFW_COCOA -I$TP/glfw/include -c $G/$f -o $out/${f%.*}.o || return 1; done
    for f in cocoa_init.m cocoa_joystick.m cocoa_monitor.m cocoa_window.m nsgl_context.m; do
      [ -f $out/${f%.*}.o ] || $CC -O2 -w -D_GLFW_COCOA -I$TP/glfw/include -c $G/$f -o $out/${f%.*}.o || return 1
    done
    GLFW_LIBS="$out/*.o -framework Cocoa -framework IOKit -framework CoreFoundation -framework QuartzCore -framework OpenGL"
  else
    for f in $common posix_time.c posix_poll.c x11_init.c x11_monitor.c x11_window.c xkb_unicode.c glx_context.c linux_joystick.c; do
      [ -f $out/${f%.*}.o ] || $CC -O2 -w -D_GLFW_X11 -I$TP/glfw/include -c $G/$f -o $out/${f%.*}.o || return 1
    done
    GLFW_LIBS="$out/*.o -lX11 -ldl -lpthread -lm"
  fi
}
if ! build_glfw; then
  echo "   bundled GLFW did not build; trying the system GLFW"
  if ! pkg-config --exists glfw3 2>/dev/null && command -v brew >/dev/null; then brew install glfw; fi
  GLFW_LIBS="$(pkg-config --cflags --libs glfw3)"
  [ "$(uname)" = "Darwin" ] && GLFW_LIBS="$GLFW_LIBS -framework OpenGL"
fi
$CXX -std=c++20 -O2 $INC viewer/viewer.cpp $OBJ/*.o $GLFW_LIBS -o build/viewer

echo ">> starting engine (book: $BOOK) and viewer; close the viewer window to stop"
build/live --data ../data.nosync/slim --speed 1 --book "$BOOK" &
ENGINE=$!
trap 'kill $ENGINE 2>/dev/null' EXIT
sleep 1
build/viewer
