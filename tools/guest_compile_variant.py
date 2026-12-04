"""Guest-only optimization variants; default preserves the canonical O2 cache."""
from __future__ import annotations

VARIANTS = ("O2", "O3")


def compile_flags(opt: str = "O2") -> list[str]:
    if opt not in VARIANTS:
        raise ValueError("unsupported guest optimization")
    return ["-std=c++20", "-" + opt, "-fPIC", "-fno-strict-aliasing", "-Wall", "-Wextra",
            "-Wno-unused-parameter", "-Wno-unused-variable", "-Wno-unused-but-set-variable"]


def variant_fingerprint(h, opt: str = "O2") -> str:
    flags = compile_flags(opt)
    if opt != "O2":
        h.update(b"\0hulk-guest-variant-v1\0")
        h.update("\0".join(flags).encode())
    return h.hexdigest()


if __name__ == "__main__":
    import hashlib
    h = hashlib.sha256(b"same prepared sources")
    assert variant_fingerprint(h.copy()) == h.hexdigest()
    assert variant_fingerprint(h.copy(), "O3") != h.hexdigest()
    assert compile_flags("O2")[1] == "-O2" and compile_flags("O3")[1] == "-O3"
    print("Guest compile variant isolation tests passed")
