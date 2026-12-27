# cmake -DIN=index.html -DOUT=ui_html.h -P embed.cmake
file(READ "${IN}" hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," bytes "${hex}")
file(WRITE "${OUT}" "#pragma once\n#include <stddef.h>\nstatic const unsigned char UI_HTML[] = {${bytes}};\nstatic const size_t UI_HTML_LEN = sizeof(UI_HTML);\n")
