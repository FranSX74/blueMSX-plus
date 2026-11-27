# Writes OUTPUT, a C file holding INPUT as `const char NAME[]` (NUL-terminated)
# and `const int NAME_size`-style length SIZE_NAME. Run with cmake -P.
file(READ "${INPUT}" _hex HEX)
string(LENGTH "${_hex}" _len)
math(EXPR _bytes "${_len} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _array "${_hex}")
string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n" _array "${_array}")
file(WRITE "${OUTPUT}"
    "/* Generated from ${INPUT}; do not edit. */\n"
    "const char ${NAME}[] = {\n${_array}0x00\n};\n"
    "const int ${SIZE_NAME} = ${_bytes};\n")
