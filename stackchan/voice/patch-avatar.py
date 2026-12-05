"""Add an optional frame-copy hook to the pinned Avatar library, idempotently."""
from pathlib import Path
import sys

path = Path(sys.argv[1])
text = path.read_text()
marker = "// StackChan remote frame hook"
if marker not in text:
    declaration = '#include "Face.h"'
    strip = "    M5.Display.endWrite();"
    if text.count(declaration) != 1 or text.count(strip) != 1:
        raise SystemExit("Avatar Face.cpp changed: review the frame hook before building")
    text = text.replace(declaration, declaration + '\n\n' + marker + '\n'
                        'extern "C" void scv_avatar_strip(M5Canvas*, int, int, bool) __attribute__((weak));')
    text = text.replace(strip, strip + '\n'
                        '    if (scv_avatar_strip) scv_avatar_strip(tmpSprite, boundingRect->getLeft(),\n'
                        '        boundingRect->getTop() + y, y == 0);')
    path.write_text(text)

# Cooperatively pause between frames. Avatar::suspend() directly suspends its
# task, possibly while holding a display or settings mutex needed by the menu.
avatar = path.with_name('Avatar.cpp')
text = avatar.read_text()
marker = '// StackChan cooperative frame gate'
if marker not in text:
    declaration = '#include "Avatar.h"'
    draw = '      avatar->draw();'
    if text.count(declaration) != 1 or text.count(draw) != 1:
        raise SystemExit('Avatar.cpp changed: review the frame gate before building')
    text = text.replace(declaration, declaration + '\n\n' + marker + '\n'
                        'extern "C" bool scv_avatar_frame_begin() __attribute__((weak));\n'
                        'extern "C" void scv_avatar_frame_end() __attribute__((weak));')
    text = text.replace(draw, '      if (!scv_avatar_frame_begin || scv_avatar_frame_begin()) {\n'
                        '        avatar->draw();\n'
                        '        if (scv_avatar_frame_end) scv_avatar_frame_end();\n'
                        '      }')
    avatar.write_text(text)
