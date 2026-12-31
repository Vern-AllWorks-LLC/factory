/* Factory: the runtime library and its headers, as data for `factory build`.
 * RUNTIME_FILE and HEADERS_FILE come from the Makefile.
 * Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License. */

/* Without this note, Linux would make the stack executable. */
#if defined(__ELF__)
#define NOTE ".section .note.GNU-stack,\"\",@progbits\n.text\n"
#else
#define NOTE ""
#endif

#ifdef __APPLE__
#define SECTION ".const_data\n"
#define NAME(s) "_" s
#elif defined(_WIN32)
#define SECTION ".section .rdata,\"dr\"\n"
#define NAME(s) s
#else
#define SECTION ".section .rodata\n"
#define NAME(s) s
#endif

#define EMBED(name, file)                                                     \
    __asm__(SECTION ".globl " NAME(name) "\n.balign 16\n" NAME(name) ":\n"    \
            ".incbin \"" file "\"\n"                                          \
            ".globl " NAME(name "_end") "\n" NAME(name "_end") ":\n.byte 0\n" \
            ".text\n" NOTE)

EMBED("embedded_runtime", RUNTIME_FILE);
EMBED("embedded_headers", HEADERS_FILE);
#ifdef MANIFEST_FILE
EMBED("embedded_manifest", MANIFEST_FILE);
#endif

typedef int embed_is_not_empty;
