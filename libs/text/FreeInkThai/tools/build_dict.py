#!/usr/bin/env python3
"""Compiles a Thai word list into the binary dictionary ThaiDictionary reads.

Usage: build_dict.py WORDS.txt OUT.bin

The word list is one word per line (UTF-8); blank lines and lines starting
with '#' (after whitespace) are skipped. Words must be Thai (U+0E01..U+0E7F).

The output is a minimal acyclic automaton (a DAFSA: the trie with identical
suffix subtrees shared), stored as nodes the reader walks in place:

  header (24 bytes, little endian):
    magic "FTD1", u32 format version (1), u32 root offset, u32 node count,
    u32 word count, u32 content hash (FNV-1a of the sorted word list)
  node:
    u8   bit 7 = a word ends here, bits 0-6 = child count
    u8   child labels, ascending (codepoint - 0x0E00)
    u24  child offsets (from the start of the blob), one per label

Deterministic: the same word list always gives the same bytes.
"""
import struct
import sys

MAGIC = b"FTD1"
VERSION = 1
HEADER = 24


def read_words(path):
    words = set()
    with open(path, encoding="utf-8-sig") as f:
        for line in f:
            w = line.strip()
            if not w or w.startswith("#"):
                continue
            for c in w:
                if not 0x0E01 <= ord(c) <= 0x0E7F:
                    raise SystemExit(f"non-Thai character U+{ord(c):04X} in {w!r}")
            words.add(w)
    return sorted(words)


def fnv1a(data, h=2166136261):
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def build(words):
    # Trie as nested dicts; key None marks a word end.
    root = {}
    for w in words:
        node = root
        for c in w:
            node = node.setdefault(ord(c) - 0x0E00, {})
        node[None] = True

    # Minimize bottom-up: identical (final, children) signatures share one node.
    registry = {}
    nodes = []  # (final, [(label, child_id)])

    def intern(node):
        children = tuple(sorted((k, intern(v)) for k, v in node.items() if k is not None))
        sig = (None in node, children)
        if sig not in registry:
            registry[sig] = len(nodes)
            nodes.append(sig)
        return registry[sig]

    sys.setrecursionlimit(10000)
    root_id = intern(root)

    # Lay nodes out children-first (ids are already post-order), then patch.
    offsets = []
    pos = HEADER
    for final, children in nodes:
        if len(children) > 0x7F:
            raise SystemExit("node with more than 127 children")
        offsets.append(pos)
        pos += 1 + 4 * len(children)
    if pos >= 1 << 24:
        raise SystemExit("dictionary too large for 24-bit offsets")
    out = bytearray(pos)
    for (final, children), off in zip(nodes, offsets):
        out[off] = (0x80 if final else 0) | len(children)
        for k, (label, _) in enumerate(children):
            out[off + 1 + k] = label
        base = off + 1 + len(children)
        for k, (_, child) in enumerate(children):
            out[base + 3 * k:base + 3 * k + 3] = offsets[child].to_bytes(3, "little")
    content = fnv1a("\n".join(words).encode("utf-8"))
    struct.pack_into("<4sIIIII", out, 0, MAGIC, VERSION, offsets[root_id], len(nodes), len(words), content)
    return bytes(out)


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    words = read_words(sys.argv[1])
    blob = build(words)
    with open(sys.argv[2], "wb") as f:
        f.write(blob)
    print(f"build_dict: {len(words)} words -> {len(blob)} bytes")


if __name__ == "__main__":
    main()
