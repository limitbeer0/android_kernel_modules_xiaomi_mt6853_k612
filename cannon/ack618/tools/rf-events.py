"""Print changes in Cannon MT6359P monitor values alongside CCCI events."""
import re
import sys
from pathlib import Path

regs = ("1b8c", "1bb0", "1bc2", "1c44", "1d20", "1d32")


def changes(lines):
    previous = None
    sample = {}
    for line in lines:
        if re.fullmatch(r"\d+\.\d+", line):
            timestamp = float(line)
            sample = {}
        elif line.startswith("pin 169 "):
            if set(sample) != set(regs):
                raise ValueError("Missing monitor values; check regmap layout")
            state = tuple(sample[r] for r in regs) + (line.split()[-1],)
            if state != previous:
                yield timestamp, " ".join(state)
                previous = state
            sample = {}
        elif line[:4] in regs:
            sample[line[:4]] = line.split()[-1]
    if previous is None:
        raise ValueError("No complete samples")


def events(lines):
    for line in lines:
        m = re.match(r"\[\s*(\d+\.\d+)\] (.*)", line)
        if m and re.search(r"md_state change|digrf_mipi.c|assert para0|starting service 'vendor.ril-daemon-mtk'", line):
            yield float(m[1]), m[2]


if __name__ == "__main__":
    samples, kernel = (Path(p).read_text(errors="replace").splitlines()
                       for p in sys.argv[1:])
    print("uptime   VFE28 VRF18 VRF12 VA09 VRFCK VBBCK GPIO169")
    for t, event in sorted([*changes(samples), *events(kernel)]):
        print(f"{t:8.3f} {event}")
