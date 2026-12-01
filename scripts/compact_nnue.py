"""Generate compact feature indices or convert the default SFNNv19 network."""

import argparse
import hashlib
import struct
import tempfile
from pathlib import Path

SOURCE_SHA256 = "cffaa7088d7df0b0399bab6b7cc9116f928262890d32f9d28cdfe8a118709ee4"
LAYOUT_HASH = 0x500CA3D1
ROW_BYTES = 1024
PAWN, KNIGHT, BISHOP, ROOK, QUEEN = range(5)

# Target planes in the original FullThreats file, in their serialized order.
THREAT_TARGETS = (
    (KNIGHT, ROOK),
    (PAWN, KNIGHT, BISHOP, ROOK, QUEEN),
    (PAWN, KNIGHT, BISHOP, ROOK),
    (PAWN, KNIGHT, BISHOP, ROOK),
    (PAWN, KNIGHT, BISHOP, ROOK, QUEEN),
)


def attacks(piece, source, target, color):
    dx = target % 8 - source % 8
    dy = target // 8 - source // 8
    if source == target:
        return False
    if piece == PAWN:
        return abs(dx) == 1 and dy == (1 if color == 0 else -1)
    if piece == KNIGHT:
        return sorted((abs(dx), abs(dy))) == [1, 2]
    diagonal = abs(dx) == abs(dy)
    straight = dx == 0 or dy == 0
    if piece == BISHOP:
        return diagonal
    if piece == ROOK:
        return straight
    return diagonal or straight


def threat_layout():
    keep = bytearray(59808)
    entries = []
    start = 0
    for color in range(2):
        for piece, targets in enumerate(THREAT_TARGETS):
            geometry = []
            stride = 0
            for source in range(64):
                if piece == PAWN and not 8 <= source < 56:
                    continue
                destinations = [sq for sq in range(64) if attacks(piece, source, sq, color)]
                geometry.extend((source, sq, stride + i) for i, sq in enumerate(destinations))
                stride += len(destinations)

            for target_color in range(2):
                for target_piece in targets:
                    pair = ((8 * color + piece + 1) << 4) | (8 * target_color + target_piece + 1)
                    for source, dest, offset in geometry:
                        if target_piece == PAWN and not 8 <= dest < 56:
                            continue
                        if piece == target_piece and source < dest:
                            continue
                        raw = start + offset
                        keep[raw] = 1
                        base_index = (pair * 64 + source) * 2 + (source < dest)
                        entries.append((base_index, raw, offset))
                    start += stride

    assert start == len(keep)
    live_rows = (raw for raw, live in enumerate(keep) if live)
    compact = {raw: index for index, raw in enumerate(live_rows)}
    # For each source and direction, discarded targets form a prefix or suffix.
    # The existing geometry offset therefore needs only one base adjustment.
    sentinel = len(compact)
    bases = [sentinel] * (256 * 64 * 2)
    for index, raw, offset in entries:
        base = compact[raw] - offset
        assert 0 <= base < sentinel and bases[index] in (sentinel, base)
        bases[index] = base
    return keep, bases


def pawn_pair_layout(threat_rows):
    keep = bytearray()
    indices = [0] * (96 * 96)
    row = threat_rows
    for a in range(96):
        for b in range(a):
            live = a % 48 != b % 48 and abs(a % 8 - b % 8) <= 1
            keep.append(live)
            if live:
                indices[a * 96 + b] = indices[b * 96 + a] = row
                row += 1
    return keep, indices


def piece_square_layout(block):
    keep = bytearray()
    for plane in range(11):
        has_piece = not (block == 0 and 6 <= plane <= 9 or block == 1 and plane == 9)
        keep.extend(has_piece and (plane >= 2 or 8 <= sq < 56) for sq in range(64))
    return keep * 32


def cpp_array(name, values):
    rows = [", ".join(map(str, values[i:i + 16])) + "," for i in range(0, len(values), 16)]
    return f"inline constexpr uint16_t {name}[] = {{\n" + "\n".join(rows) + "\n};\n"


def write_atomic(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
        tmp = Path(out.name)
        try:
            out.write(data)
            out.close()
            tmp.replace(path)
        finally:
            tmp.unlink(missing_ok=True)


def convert_network(source, target, masks):
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
        raise ValueError(f"unexpected source network: {source}")

    description_size = struct.unpack_from("<I", data, 8)[0]
    stack_header = 12 + description_size
    raw_stacks = struct.unpack_from("<I", data, stack_header + 4)[0]
    transformer = stack_header + 12 + 2 * raw_stacks
    pos = transformer + 4 + 2 * ROW_BYTES  # Transformer hash and int16 biases
    output = bytearray(data[:pos])
    for offset in (4, transformer):
        old_hash = struct.unpack_from("<I", data, offset)[0]
        struct.pack_into("<I", output, offset, old_hash ^ LAYOUT_HASH)
    for mask in masks:
        for live in mask:
            if live:
                output.extend(data[pos:pos + ROW_BYTES])
            pos += ROW_BYTES
    output.extend(data[pos:])  # Dense layers
    digest = hashlib.sha256(output).hexdigest()
    if target.name != f"nn-{digest[:12]}.nnue":
        raise ValueError(f"output network hash {digest} does not match {target.name}")
    write_atomic(target, output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--header", type=Path)
    action.add_argument("--network", nargs=2, type=Path, metavar=("SOURCE", "TARGET"))
    args = parser.parse_args()

    threats, bases = threat_layout()
    threat_rows = sum(threats)
    pairs, indices = pawn_pair_layout(threat_rows)
    blocks = [piece_square_layout(block) for block in range(3)]
    sizes = [sum(mask) for mask in blocks]
    if args.header:
        header = (
            "// Generated by scripts/compact_nnue.py\n#pragma once\n#include <cstdint>\n"
            "namespace Stockfish::Eval::NNUE::CompactLayout {\n"
            + cpp_array("ThreatBase", bases) + cpp_array("PairIndex", indices)
            + f"inline constexpr int ThreatRows = {threat_rows}, PairRows = {sum(pairs)}, "
            + f"PsqRows = {sum(sizes)};\n"
            + f"inline constexpr int PsqStart[] = {{0, {sizes[0]}, {sum(sizes[:2])}}};\n"
            + "inline constexpr int KingBucketStride[] = {" + ", ".join(str(n // 32) for n in sizes) + "};\n"
            + f"inline constexpr uint32_t Hash = 0x{LAYOUT_HASH:08x};\n}}\n"
        )
        write_atomic(args.header, header.encode())
    else:
        convert_network(*args.network, [threats, pairs, *blocks])


if __name__ == "__main__":
    main()
