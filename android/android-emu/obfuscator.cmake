function(generate_random_key OUT_VAR)
    string(RANDOM LENGTH 32 ALPHABET "0123456789ABCDEF" RANDOM_KEY)
    set(OUTPUT_KEY "")
    foreach(IDX RANGE 0 30 2)
        string(SUBSTRING "${RANDOM_KEY}" ${IDX} 2 BYTE)
        string(APPEND OUTPUT_KEY "0x${BYTE},")
    endforeach()
    string(REGEX REPLACE ",$" "" OUTPUT_KEY "${OUTPUT_KEY}")
    set(${OUT_VAR} "${OUTPUT_KEY}" PARENT_SCOPE)
endfunction()

macro(setup_string_obfuscation)
    generate_random_key(OBFUSCATION_KEY)
    
    set(XOR_BYTES_CODE "")
    foreach(BLOCK RANGE 0 511)
        set(LINE "        ")
        foreach(OFFSET RANGE 0 7)
            set(IDX ${BLOCK})
            math(EXPR IDX "${BLOCK} * 8 + ${OFFSET}")
            string(APPEND LINE "XOR_BYTE(str, ${IDX}), ")
        endforeach()
        string(APPEND XOR_BYTES_CODE "${LINE}\\\n")
    endforeach()
    
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/obfuscation_config.h
        "#ifndef OBFUSCATION_CONFIG_H\n"
        "#define OBFUSCATION_CONFIG_H\n\n"
        "#include <stdint.h>\n"
        "#include <string.h>\n\n"
        "static const unsigned char __obfuscation_key[] = {${OBFUSCATION_KEY}};\n\n"
        "#define XOR_BYTE(str, i) \\\n"
        "    ((i < sizeof(str) - 1 && str[i] != '\\0') ? \\\n"
        "        (((((unsigned char)str[i] ^ __obfuscation_key[i % sizeof(__obfuscation_key)]) >> 4) & 0x0F) + 1) : 0), \\\n"
        "    ((i < sizeof(str) - 1 && str[i] != '\\0') ? \\\n"
        "        ((((unsigned char)str[i] ^ __obfuscation_key[i % sizeof(__obfuscation_key)]) & 0x0F) + 1) : 0)\n\n"
        "#define OBFUSCATE_STR(str) \\\n"
        "    (const char[]){ \\\n"
        "${XOR_BYTES_CODE}"
        "        '\\0' \\\n"
        "    }\n\n"
        "#define DEOBFUSCATE_STR(str) \\\n"
        "    __extension__ ({ \\\n"
        "        const unsigned char *__encrypted__ = (const unsigned char *)(str); \\\n"
        "        static char __result__[4096]; \\\n"
        "        memset(__result__, 0, sizeof(__result__)); \\\n"
        "        int __i, __j; \\\n"
        "        for (__i = 0, __j = 0; __i < 4095 && __encrypted__[__i] != 0; __i += 2, __j++) { \\\n"
        "            if (__encrypted__[__i] == 0) break; \\\n"
        "            unsigned char __key = __obfuscation_key[__j % sizeof(__obfuscation_key)]; \\\n"
        "            unsigned char __high = (__encrypted__[__i] - 1) & 0x0F; \\\n"
        "            unsigned char __low = (__encrypted__[__i+1] - 1) & 0x0F; \\\n"
        "            unsigned char __decoded = (__high << 4) | __low; \\\n"
        "            __result__[__j] = __decoded ^ __key; \\\n"
        "        } \\\n"
        "        __result__[__j] = '\\0'; \\\n"
        "        (const char *)(__result__); \\\n"
        "    })\n\n"
        "#endif // OBFUSCATION_CONFIG_H\n"
    )
    
    add_compile_definitions(ENABLE_STRING_OBFUSCATION)
endmacro()