#!/usr/bin/env python3
"""Histogram and slowest frames of a frame log (written with --frame-log FILE)."""
import argparse
import collections

BINS = [0, 8, 16, 25, 33, 50, 80, 120, float("inf")]


def read(path):
    rows = []
    with open(path) as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            fields = line.split()
            rows.append((int(fields[0]), float(fields[1]), float(fields[2]), fields[3:]))
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+")
    parser.add_argument("--slowest", type=int, default=8, help="frames listed (default 8)")
    parser.add_argument("--over", type=float, default=25.0, help="only frames slower than this, in ms (default 25)")
    args = parser.parse_args()
    for path in args.logs:
        rows = read(path)
        if not rows:
            print(f"{path}: no frames")
            continue
        body = rows[1:]     # the first frame carries the start
        counts = collections.Counter()
        for r in body:
            for i in range(len(BINS) - 1):
                if BINS[i] <= r[1] < BINS[i + 1]:
                    counts[i] += 1
        worst = max((r[1] for r in body), default=0.0)
        print(f"{path}: {len(rows)} frames, first {rows[0][1]:.0f} ms, slowest after it {worst:.1f} ms")
        print("  " + "  ".join(f"[{BINS[i]:g},{BINS[i + 1]:g}):{counts[i]}" for i in range(len(BINS) - 1)))
        for r in sorted(body, key=lambda r: -r[1])[: args.slowest]:
            if r[1] < args.over:
                break
            print(f"  frame {r[0]}: {r[1]:.1f} ms (work {r[2]:.1f})  " + " ".join(r[3][:10]))


if __name__ == "__main__":
    main()
