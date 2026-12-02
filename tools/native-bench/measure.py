"""Compare two native Linux Stockfish builds on one logical CPU."""
import argparse
import csv
import hashlib
import json
import math
import os
import random
import re
import statistics
import subprocess
from pathlib import Path

NODES = 1473344
BLOCKS = 15
STUDENT_T_14 = 2.144787  # Two-sided 95% interval on the 15 block means.


def run_bench(binary, output):
    proc = subprocess.run(
        [str(binary.resolve()), "bench", "16", "1", "13", "default", "depth"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=240,
    )
    output.write_text(proc.stdout)
    proc.check_returncode()
    nodes = int(re.search(r"Nodes searched\s*:\s*(\d+)", proc.stdout)[1])
    ms = int(re.search(r"Total time \(ms\)\s*:\s*(\d+)", proc.stdout)[1])
    if nodes != NODES or ms <= 0:
        raise ValueError(f"{binary}: nodes={nodes}, ms={ms}")
    bestmoves = [line for line in proc.stdout.splitlines() if line.startswith("bestmove")]
    if len(bestmoves) != 51:
        raise ValueError(f"{binary}: {len(bestmoves)} bestmove lines")
    return ms, bestmoves


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("compact", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    artifacts = args.output
    artifacts.mkdir(exist_ok=True, parents=True)
    cpu = min(os.sched_getaffinity(0))
    os.sched_setaffinity(0, {cpu})
    binaries = {"base": args.base, "compact": args.compact}
    hashes = {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in binaries.items()}
    expected = None
    for name in ("base", "compact", "compact", "base"):
        _, moves = run_bench(binaries[name], artifacts / f"{name}-warmup.log")
        if expected is not None and moves != expected:
            raise ValueError("Different best moves in warm-up")
        expected = moves

    rng = random.Random(6107)
    block_means = []
    series = {name: [] for name in binaries}
    with (artifacts / "pairs.csv").open("w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["block", "pair", "order", "build", "nodes", "ms", "nps"])
        for block in range(1, BLOCKS + 1):
            order = list(binaries)
            rng.shuffle(order)
            ratios = []
            for pair, sequence in enumerate((order, order[::-1]), start=1):
                times = {}
                for index, name in enumerate(sequence, start=1):
                    ms, moves = run_bench(binaries[name], artifacts / f"{name}-last.log")
                    if moves != expected:
                        raise ValueError(f"Different best moves in block {block}")
                    times[name] = ms
                    nps = NODES * 1000 / ms
                    series[name].append(nps)
                    writer.writerow([block, pair, index, name, NODES, ms, nps])
                ratios.append(math.log(times["base"] / times["compact"]))
            block_means.append(statistics.mean(ratios))
            f.flush()
            print(f"Block {block}/{BLOCKS}: {100 * math.expm1(block_means[-1]):+.2f}%", flush=True)

    mean = statistics.mean(block_means)
    margin = STUDENT_T_14 * statistics.stdev(block_means) / math.sqrt(BLOCKS)
    result = {
        "cpu": cpu, "sha256": hashes, "pairs": 2 * BLOCKS, "signature": NODES,
        "percent_change": 100 * math.expm1(mean),
        "paired_95_percent_interval": [100 * math.expm1(mean - margin), 100 * math.expm1(mean + margin)],
        "median_nps": {name: statistics.median(values) for name, values in series.items()},
    }
    (artifacts / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result), flush=True)


if __name__ == "__main__":
    main()
