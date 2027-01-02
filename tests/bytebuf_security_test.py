#!/usr/bin/env python3
"""Build and exercise the real Flipper byte buffer with sanitizers."""

from pathlib import Path
import os
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
CORE = Path(os.environ.get("DFC_CORE_DIR", ROOT / "lib/dfc-core")).resolve()
HARNESS = r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>

#include "dfc_bytebuf.h"

static size_t fake_max_free_block = SIZE_MAX;

size_t memmgr_heap_get_max_free_block(void) {
    return fake_max_free_block;
}

int main(void) {
    assert(dfc_bytebuf_alloc(DFC_BYTEBUF_MAX + 1u) == NULL);

    fake_max_free_block = sizeof(DfcByteBuf) - 1u;
    assert(dfc_bytebuf_alloc(DFC_BYTEBUF_MAX) == NULL);
    fake_max_free_block = SIZE_MAX;

    DfcByteBuf* buffer = dfc_bytebuf_alloc(DFC_BYTEBUF_MAX);
    assert(buffer != NULL);
#ifdef DFC_BYTEBUF_TRACKS_OVERFLOW
    assert(!dfc_bytebuf_overflowed(buffer));
#endif

    // Filling the buffer to its exact capacity must not flag overflow; one byte
    // past capacity must set the flag, and reset must clear it.
    uint8_t full[DFC_BYTEBUF_MAX];
    for(size_t i = 0; i < sizeof(full); i++) full[i] = (uint8_t)i;
    dfc_bytebuf_append_bytes(buffer, full, sizeof(full));
    assert(buffer->size_bytes == DFC_BYTEBUF_MAX);
#ifdef DFC_BYTEBUF_TRACKS_OVERFLOW
    assert(!dfc_bytebuf_overflowed(buffer));
#endif
    const uint8_t value = 0xA5;
    dfc_bytebuf_append_byte(buffer, value);
    assert(buffer->size_bytes == DFC_BYTEBUF_MAX);
#ifdef DFC_BYTEBUF_TRACKS_OVERFLOW
    assert(dfc_bytebuf_overflowed(buffer));
    dfc_bytebuf_reset(buffer);
    assert(!dfc_bytebuf_overflowed(buffer));
#endif

    buffer->size_bytes = SIZE_MAX;
    dfc_bytebuf_append_bytes(buffer, &value, 1);
    assert(buffer->size_bytes == SIZE_MAX);
    dfc_bytebuf_append_byte(buffer, value);
    assert(buffer->size_bytes == SIZE_MAX);

    buffer->size_bytes = DFC_BYTEBUF_MAX;
    dfc_bytebuf_append_bytes(buffer, &value, SIZE_MAX);
    assert(buffer->size_bytes == DFC_BYTEBUF_MAX);
    assert(dfc_bytebuf_get_byte(buffer, DFC_BYTEBUF_MAX) == 0);
#ifdef DFC_BYTEBUF_TRACKS_OVERFLOW
    assert(dfc_bytebuf_overflowed(buffer));
    dfc_bytebuf_reset(buffer);
    assert(!dfc_bytebuf_overflowed(buffer));
#endif

    dfc_bytebuf_free(buffer);
    return 0;
}
"""


def main() -> None:
    compiler = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory() as temporary:
        temp = Path(temporary)
        (temp / "furi.h").write_text("#include <stdlib.h>\n")
        memmgr_dir = temp / "furi/core"
        memmgr_dir.mkdir(parents=True, exist_ok=True)
        (memmgr_dir / "memmgr.h").write_text(
            "#include <stddef.h>\nsize_t memmgr_heap_get_max_free_block(void);\n"
        )
        harness = temp / "bytebuf_harness.c"
        harness.write_text(HARNESS)
        executable = temp / "bytebuf_harness"
        subprocess.run(
            [
                compiler,
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
                f"-I{temp}",
                f"-I{CORE / 'port'}",
                str(ROOT / "port/dfc_bytebuf_flipper.c"),
                str(harness),
                "-o",
                str(executable),
            ],
            check=True,
        )
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
