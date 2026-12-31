#!/usr/bin/env python3
"""Generate constexpr C runtime strings from the checked-in modular headers.

src/compile/c_runtime_cov.h is the shared pure-C99 core and the gcov view.
Its embedded string starts with a newline so CGen's `#line 1` maps the first
content line back onto line 1 of that file.

Small platform/backend adapter fragments live in src/compile/runtime/*.h and
are embedded alongside it so CGen and each JIT backend can assemble a complete
translation unit with zero C preprocessor directives.
"""

import pathlib
import sys

DELIMITER = b")FLRT"

FRAGMENTS = [
    ("kCRuntimeStdHosted", "std_hosted.h"),
    ("kCRuntimeStdFreestandingLp64", "std_freestanding_lp64.h"),
    ("kCRuntimeStdFreestandingLlp64", "std_freestanding_llp64.h"),
    ("kCRuntimeStdFreestanding", "std_freestanding.h"),
    ("kCRuntimeFrameTrack", "frame_track.h"),
    ("kCRuntimeFrameEh", "frame_eh.h"),
    ("kCRuntimeStrTcc", "str_tcc.h"),
    ("kCRuntimeStrC", "str_c.h"),
]


def emit_raw_string(name: str, body: bytes, leading_newline: bool) -> bytes:
    if DELIMITER in body:
        raise ValueError(f"{name} contains raw-string delimiter {DELIMITER.decode()}")
    nl = b"\n" if leading_newline else b""
    return b'inline constexpr const char *' + name.encode() + b' = R"FLRT(' + nl + body + b')FLRT";\n'


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: gen_c_runtime_embed.py INPUT OUTPUT", file=sys.stderr)
        return 2
    src = pathlib.Path(sys.argv[1])
    dst = pathlib.Path(sys.argv[2])
    rt_dir = src.parent / "runtime"

    parts = [emit_raw_string("kCRuntimeHeader", src.read_bytes(), leading_newline=True)]
    for const_name, fname in FRAGMENTS:
        fpath = rt_dir / fname
        parts.append(emit_raw_string(const_name, fpath.read_bytes(), leading_newline=False))

    text = b"".join(parts)
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.is_file() and dst.read_bytes() == text:
        return 0
    tmp = dst.with_suffix(dst.suffix + ".tmp")
    tmp.write_bytes(text)
    tmp.replace(dst)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
