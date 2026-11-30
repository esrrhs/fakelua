#!/usr/bin/env python3
"""Generate the constexpr C runtime string from the single checked-in body.

src/compile/c_runtime_cov.h is the editable source and the gcov view. The
generated embed starts with a newline so CGen's `#line 1` maps the first
content line back onto line 1 of that file.
"""

import pathlib
import sys

DELIMITER = b")FLRT"


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: gen_c_runtime_embed.py INPUT OUTPUT", file=sys.stderr)
        return 2
    src = pathlib.Path(sys.argv[1])
    dst = pathlib.Path(sys.argv[2])
    body = src.read_bytes()
    if DELIMITER in body:
        print(f"{src} contains raw-string delimiter {DELIMITER.decode()}", file=sys.stderr)
        return 1
    text = b'inline constexpr const char *kCRuntimeHeader = R"FLRT(\n' + body + b')FLRT";\n'
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.is_file() and dst.read_bytes() == text:
        return 0
    tmp = dst.with_suffix(dst.suffix + ".tmp")
    tmp.write_bytes(text)
    tmp.replace(dst)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
