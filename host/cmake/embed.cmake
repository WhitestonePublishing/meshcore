# cmake -DDIR=ui -DOUT=ui_files.h -P embed.cmake : turns the UI files into one C++ header
set(FILES "/|index.html|text/html" "/archivo.woff2|archivo.woff2|font/woff2" "/logo.webp|logo.webp|image/webp"
          "/mark.webp|mark.webp|image/webp" "/favicon.png|favicon.png|image/png"
          "/leaflet.js|leaflet.js|text/javascript" "/leaflet.css|leaflet.css|text/css"
          "/changelog.md|../CHANGELOG.md|text/markdown" "/export.js|export.js|text/javascript" "/jspdf.js|jspdf.js|text/javascript"
          "/pdf-regular.ttf|pdf-regular.ttf|font/ttf" "/pdf-bold.ttf|pdf-bold.ttf|font/ttf")
set(data "")
set(table "")
set(n 0)
foreach(entry IN LISTS FILES)
  string(REPLACE "|" ";" e "${entry}")
  list(GET e 0 path)
  list(GET e 1 file)
  string(REGEX REPLACE "^[^|]*[|][^|]*[|]" "" type "${entry}")
  file(READ "${DIR}/${file}" hex HEX)
  string(REGEX REPLACE "(..)" "0x\\1," bytes "${hex}")
  string(APPEND data "static const unsigned char UI_${n}[] = {${bytes}};\n")
  string(APPEND table "  { \"${path}\", UI_${n}, sizeof(UI_${n}), \"${type}\" },\n")
  math(EXPR n "${n} + 1")
endforeach()
file(WRITE "${OUT}" "#pragma once\n#include <stddef.h>\n${data}struct UiFile { const char* path; const unsigned char* data; size_t size; const char* type; };\nstatic const UiFile UI_FILES[] = {\n${table}};\n")
