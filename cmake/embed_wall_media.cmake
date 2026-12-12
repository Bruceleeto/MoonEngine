# Embeds assets/wall.bpack (the user's own content, gitignored) into the
# executable. When the file is absent the same symbols are emitted empty.
# Usage: cmake -DOUT=<file.c> -DIN=<wall.bpack> -P embed_wall_media.cmake
if(EXISTS "${IN}")
  file(READ "${IN}" hex HEX)
  string(LENGTH "${hex}" len)
  math(EXPR bytes "${len} / 2")
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," hex "${hex}")
  string(REGEX REPLACE "(0x[0-9a-f][0-9a-f],){24}" "\\0\n" hex "${hex}")
  set(content "/* Generated from assets/wall.bpack. */\n#include <stddef.h>\nconst unsigned char moon_wall_media_pack[] = {\n${hex}0x00};\nconst unsigned long moon_wall_media_pack_len = ${bytes}UL;\n")
else()
  set(content "/* assets/wall.bpack absent: no built-in car wall. */\n#include <stddef.h>\nconst unsigned char moon_wall_media_pack[] = {0};\nconst unsigned long moon_wall_media_pack_len = 0UL;\n")
endif()
file(WRITE "${OUT}" "${content}")
