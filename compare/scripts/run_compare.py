#!/usr/bin/env python3
"""
run_compare.py - runs every comparison experiment and writes results/.

Run inside the dev container after `make -C compare`:
    python3 scripts/run_compare.py                 # everything
    python3 scripts/run_compare.py accuracy        # one part: accuracy | timing | speed
    python3 scripts/run_compare.py plots           # only redraw the plots from results/*.csv

Two levels are compared:
  * FFT engine : FFTTimed (abstract engine) vs. the R2DIF engine, the Accellera SystemC
                 example and three open-source RTL engines (dblclockfft, r22sdf,
                 fft-accelerator-fpga). The RTL designs have no DMA or memory.
  * Whole Core : Abstract Core (DMA + FFTTimed) vs. R2DIF Core (DMA + R2DIF engine),
                 both behind the same AXI memory and driven by the same testbench.

Outputs (results/): accuracy.csv, timing.csv, speed.csv, plots/*.png
"""
import csv
import os
import statistics
import subprocess
import sys
import tempfile

import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

HERE = os.path.dirname(os.path.abspath(__file__))
COMPARE = os.path.dirname(HERE)
BUILD = os.path.join(COMPARE, "build")
STIM_DIR = os.path.join(BUILD, "stimulus")
RESULTS = os.path.join(COMPARE, "results")
PLOTS = os.path.join(RESULTS, "plots")
for d in (STIM_DIR, PLOTS):
    os.makedirs(d, exist_ok=True)

SIZES = [16, 64, 128, 256, 1024]
PLOT_N = 128               # the size shown in the plots (every engine except Accellera exists at 128)
AMP = 16000                # input samples in +-16000: about half of the 16-bit range
ACCELLERA_FXPT_AMP = 1000  # the 16-bit Accellera example overflows above about +-1400
LONG_RUN = 32              # blocks back to back in the timing test
SPEED_SAMPLES = 1 << 18    # same workload for every model in the speed test
SPEED_RUNS = 3

# key: (label, sizes it exists at, level)
MODELS = {
    "fft_timed":      ("FFTTimed (abstract engine)",                SIZES,           "engine"),
    "r2dif":          ("R2DIF engine (SystemC, pipelined)",         SIZES,           "engine"),
    "accellera_flpt": ("Accellera example (SystemC, float)",        [16],            "engine"),
    "accellera_fxpt": ("Accellera example (SystemC, 16-bit fixed)", [16],            "engine"),
    "dblclockfft":    ("dblclockfft (RTL, pipelined)",              SIZES,           "engine"),
    "r22sdf":         ("r22sdf (RTL, pipelined)",                   [64, 128, 1024], "engine"),
    "fft_accel":      ("fft-accelerator (RTL, memory-based)",       SIZES,           "engine"),
    "abstract_core":  ("Abstract Core (DMA + FFTTimed)",            SIZES,           "core"),
    "r2dif_core":     ("R2DIF Core (DMA + R2DIF engine)",           SIZES,           "core"),
}
RTL = ("dblclockfft", "r22sdf", "fft_accel")

# One colour per model family, the same in every plot.
FAMILY_COLOR = {"Abstract model": "#257de0", "R2DIF": "#f47230", "Open-source designs": "#9a9a9a"}
INK, INK_LIGHT = "#191919", "#666666"


def label(m):
    return MODELS[m][0]


def short(m):
    return label(m).split(" (")[0]


def exists(m, n):
    return n in MODELS[m][1]


def family(m):
    if m in ("fft_timed", "abstract_core"):
        return "Abstract model"
    if m in ("r2dif", "r2dif_core"):
        return "R2DIF"
    return "Open-source designs"


def color(m):
    return FAMILY_COLOR[family(m)]


# --------------------------------------------------------------------------- plot style
plt.rcParams.update({
    "font.size": 9, "axes.titlesize": 10, "axes.titleweight": "bold", "axes.titlelocation": "left",
    "axes.edgecolor": INK_LIGHT, "axes.labelcolor": INK, "xtick.color": INK_LIGHT,
    "ytick.color": INK, "axes.spines.top": False, "axes.spines.right": False,
    "grid.color": "#e6e6e6", "grid.linewidth": 0.8,
    "legend.frameon": False, "figure.dpi": 150, "savefig.bbox": "tight",
})


def family_legend(fig):
    handles = [plt.Rectangle((0, 0), 1, 1, color=c) for c in FAMILY_COLOR.values()]
    fig.legend(handles, FAMILY_COLOR.keys(), loc="upper right", ncol=3, fontsize=8)


def save(fig, name):
    fig.savefig(os.path.join(PLOTS, name))
    plt.close(fig)


# --------------------------------------------------------------------------- running
def stimulus(n, blocks, amp=AMP, seed=1):
    """Make (once) and return the path of a random input file that every testbench reads.

    Format: first line "<N> <blocks>", then one "<re> <im>" integer sample per line.
    """
    path = os.path.join(STIM_DIR, f"random_n{n}_b{blocks}_a{amp}_s{seed}.txt")
    if not os.path.exists(path):
        rng = np.random.default_rng(seed)
        x = rng.integers(-amp, amp + 1, size=(n * blocks, 2))
        with open(path, "w") as f:
            f.write(f"{n} {blocks}\n")
            f.write("".join(f"{re} {im}\n" for re, im in x))
    return path


def read_stimulus(path):
    a = np.loadtxt(path, dtype=np.int64, skiprows=1).reshape(-1, 2)
    return a[:, 0] + 1j * a[:, 1]


def command(model, n, stim, csv_path, repeat, timing, interval):
    """Command line for one testbench run. timing = (T1, T2, T3) for FFTTimed."""
    t = [str(v) for v in timing]
    if model == "fft_timed":
        return [f"{BUILD}/fft_timed_n{n}", stim, csv_path, str(repeat), *t, str(interval)], None
    if model == "r2dif":
        return [f"{BUILD}/r2dif_n{n}", stim, csv_path, str(repeat)], None
    if model == "abstract_core":
        return [f"{BUILD}/abstract_core_n{n}", stim, csv_path, *t], None
    if model == "r2dif_core":
        return [f"{BUILD}/r2dif_core_n{n}", stim, csv_path], None
    if model.startswith("accellera"):
        return [f"{BUILD}/{model}", stim, csv_path, str(repeat)], None
    return ["./tb", stim, csv_path, str(repeat)], f"{BUILD}/{model}_n{n}"   # RTL: run in its build folder


def run(model, n, stim, repeat=1, log=True, timing=(8, 1, 1), interval=1):
    """Run one testbench. Returns its RESULT values and, if log, the cycle/value data."""
    with tempfile.TemporaryDirectory() as tmp:
        csv_path = os.path.join(tmp, "run.csv") if log else "none"
        cmd, cwd = command(model, n, os.path.abspath(stim), csv_path, repeat, timing, interval)
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
        if p.returncode != 0:
            raise RuntimeError(f"{' '.join(cmd)} failed:\n{p.stdout[-1500:]}\n{p.stderr[-1500:]}")
        line = [l for l in p.stdout.splitlines() if l.startswith("RESULT")][-1]
        res = {k: float(v) for k, v in (kv.split("=") for kv in line.split()[1:])}
        if log:
            rows = list(csv.DictReader(open(csv_path)))
            res["in_cycle"] = np.array([int(r["cycle"]) for r in rows if r["dir"] == "in"])
            out = [r for r in rows if r["dir"] == "out"]
            res["out_cycle"] = np.array([int(r["cycle"]) for r in out])
            res["out"] = np.array([float(r["re"]) + 1j * float(r["im"]) for r in out])
    return res


def load_csv(name):
    """Read a results CSV back, turning numbers into int/float."""
    def num(v):
        for t in (int, float):
            try:
                return t(v)
            except ValueError:
                pass
        return v
    with open(os.path.join(RESULTS, name)) as f:
        return [{k: num(v) for k, v in r.items()} for r in csv.DictReader(f)]


def save_csv(name, rows):
    with open(os.path.join(RESULTS, name), "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)


# --------------------------------------------------------------------------- 1. accuracy
def snr_db(y, ref):
    """Signal-to-noise ratio of y against the exact answer ref, in dB (the 'noise' is the error)."""
    err = np.sum(np.abs(ref - y) ** 2)
    return 10 * np.log10(np.sum(np.abs(ref) ** 2) / err) if err > 0 else 300.0


def accuracy():
    """Same random input to every model; compare with numpy's FFT in double precision."""
    print("== 1. accuracy")
    rows = []
    blocks = 16
    for n in SIZES:
        for m in MODELS:
            if not exists(m, n):
                continue
            amp = ACCELLERA_FXPT_AMP if m == "accellera_fxpt" else AMP
            stim = stimulus(n, blocks, amp)
            x = read_stimulus(stim)
            ref = np.concatenate([np.fft.fft(x[b * n:(b + 1) * n]) for b in range(blocks)])
            y = run(m, n, stim)["out"][:len(ref)]
            # The RTL cores scale their output down by a power of two by design;
            # undo that exact power of two before comparing.
            scale = 2.0 ** round(np.log2(np.real(np.vdot(y, ref) / np.vdot(y, y)))) if m in RTL else 1.0
            s = snr_db(scale * y, ref)
            # Accurate bits = log2(RMS of exact answer / RMS of error) = SNR / 6.02:
            # every extra correct bit halves the error, which is 20*log10(2) = 6.02 dB.
            bits = s / 6.02
            rows.append({"N": n, "model": m, "input_amplitude": amp, "output_scale": scale,
                         "snr_db": round(s, 1), "accurate_bits": round(bits, 1)})
            print(f"  N={n:5d} {m:15s} SNR={s:6.1f} dB = {bits:4.1f} bits")
    save_csv("accuracy.csv", rows)
    plot_accuracy(rows)


def plot_accuracy(rows):
    pts = sorted((r["snr_db"] / 6.02, r["model"]) for r in rows if r["N"] == PLOT_N)
    fig, ax = plt.subplots(figsize=(8, 3.6))
    y = np.arange(len(pts))
    ax.barh(y, [b for b, _ in pts], height=0.7, color=[color(m) for _, m in pts])
    for yi, (b, _) in zip(y, pts):
        ax.text(b + 0.6, yi, f"{b:.0f}", va="center", color=INK, fontsize=8)
    ax.set_yticks(y, [label(m) for _, m in pts])
    ax.set_xlabel("Accurate bits of the output (higher is more accurate)")
    ax.xaxis.grid(True); ax.set_axisbelow(True)
    ax.set_title(f"Accuracy of each model against an exact FFT (numpy, double precision), N={PLOT_N}")
    fig.tight_layout(rect=(0, 0, 1, 0.92))
    family_legend(fig)
    save(fig, "accuracy.png")


# --------------------------------------------------------------------------- 2. timing
def total_cycles(r, model):
    """Cycles for the whole job: first input to last output (engine) or start to done (Core)."""
    if MODELS[model][2] == "core":
        return int(r["cycles"])
    return int(r["out_cycle"].max() - r["in_cycle"][0])


def gap_after_input(r, n):
    """Cycles from the last input of block 0 to its first output."""
    return int(np.min(r["out_cycle"][:n]) - r["in_cycle"][n - 1])


def set_timing(ref, n):
    """Choose FFTTimed's T1/T2/T3 so that ONE block takes exactly as long as in the reference.

    Every reference here gives one output per clock, so T2 = 0 and T3 = 1; only T1 is chosen.
    Engines: T1 = (reference's gap from last input to first output) - (FFTTimed's own gap at T1 = 0).
    Cores:   T1 = (reference's start-to-done)                        - (Abstract Core's at T1 = 0).
    Returns (T1, T2, T3) and the input interval (cycles between input samples).
    """
    stim = stimulus(n, 1)
    r = run(ref, n, stim)
    if MODELS[ref][2] == "core":
        base = run("abstract_core", n, stim, timing=(0, 0, 1))
        return (max(0, total_cycles(r, ref) - total_cycles(base, "abstract_core")), 0, 1), 1
    every = int(round(np.median(np.diff(r["in_cycle"])))) if len(r["in_cycle"]) > 1 else 1
    spacing = np.mean(np.diff(np.sort(r["out_cycle"][:n])))
    base = run("fft_timed", n, stim, timing=(0, 0, 1), interval=every)
    t1 = max(0, gap_after_input(r, n) - gap_after_input(base, n))
    return (t1, max(0, int(round(spacing)) - 1), 1), every


def timing():
    """Set T1/T2/T3 from 1 block of each reference, then compare a run of 32 blocks."""
    print("== 2. timing")
    refs = [(m, n) for n in SIZES for m in ("fft_accel", "r2dif", "r2dif_core", "r22sdf", "dblclockfft")
            if exists(m, n)]
    refs += [("accellera_flpt", 16), ("accellera_fxpt", 16)]
    rows = []
    for ref, n in refs:
        abstract = "abstract_core" if MODELS[ref][2] == "core" else "fft_timed"
        t, every = set_timing(ref, n)
        row = {"reference": ref, "N": n, "abstract_model": abstract,
               "T1": t[0], "T2": t[1], "T3": t[2], "input_every": every}
        for b in (1, LONG_RUN):
            stim = stimulus(n, b)
            row[f"reference_cycles_{b}"] = total_cycles(run(ref, n, stim), ref)
            row[f"abstract_cycles_{b}"] = total_cycles(run(abstract, n, stim, timing=t, interval=every), abstract)
        row["error_pct"] = round(100 * (row[f"abstract_cycles_{LONG_RUN}"] / row[f"reference_cycles_{LONG_RUN}"] - 1), 2)
        rows.append(row)
        print(f"  {ref:15s} N={n:5d} T1/T2/T3={t}  1 block: {row['reference_cycles_1']}/{row['abstract_cycles_1']}  "
              f"{LONG_RUN} blocks: {row[f'reference_cycles_{LONG_RUN}']}/{row[f'abstract_cycles_{LONG_RUN}']} "
              f"({row['error_pct']:+}%)")
    save_csv("timing.csv", rows)
    plot_timing(rows)


def plot_timing(rows):
    plot_cycles_per_block(rows)
    plot_timeline(rows)


def plot_cycles_per_block(rows):
    """Average cycles per block over 32 blocks, each reference next to the abstract model."""
    sel = [r for r in rows if r["N"] == PLOT_N]
    fig, ax = plt.subplots(figsize=(8, 3.8))
    h = 0.36
    for i, r in enumerate(sel):
        y = len(sel) - 1 - i
        ref_c = r[f"reference_cycles_{LONG_RUN}"] / LONG_RUN
        abs_c = r[f"abstract_cycles_{LONG_RUN}"] / LONG_RUN
        ax.barh(y + h / 2 + 0.01, ref_c, h, color=color(r["reference"]))
        ax.barh(y - h / 2 - 0.01, abs_c, h, color=color(r["abstract_model"]))
        ax.text(ref_c, y + h / 2, f"  {ref_c:.0f}", va="center", fontsize=8, color=INK)
        ax.text(abs_c, y - h / 2, f"  {abs_c:.0f}  (T1={r['T1']})", va="center", fontsize=8, color=INK)
    ax.set_yticks(range(len(sel)), [label(r["reference"]) for r in reversed(sel)])
    ax.set_xlabel(f"Clock cycles per block, averaged over {LONG_RUN} blocks back to back (lower is faster)")
    ax.xaxis.grid(True); ax.set_axisbelow(True)
    ax.set_xlim(0, max(r[f"abstract_cycles_{LONG_RUN}"] for r in sel) / LONG_RUN * 1.3)
    ax.set_title(f"Cycles per block: each design and the abstract model with T1/T2/T3 set to match it, N={PLOT_N}")
    fig.tight_layout(rect=(0, 0, 1, 0.92))
    family_legend(fig)
    save(fig, "cycles_per_block.png")


BLOCK_COLOR = ("#257de0", "#f47230", "#00b894")   # block 0, 1, 2


def plot_timeline(rows, blocks=3):
    """Data flow: when each block goes in and comes out, for each engine and FFTTimed set to match it."""
    n = PLOT_N
    stim = stimulus(n, blocks)
    refs = ("r2dif", "r22sdf", "dblclockfft", "fft_accel")
    fig, axs = plt.subplots(len(refs), 1, figsize=(9, 1.65 * len(refs)), sharex=True)
    for ax, ref in zip(axs, refs):
        c = next(r for r in rows if r["reference"] == ref and r["N"] == n)
        t = (c["T1"], c["T2"], c["T3"])
        lanes = ((short(ref), run(ref, n, stim)),
                 ("FFTTimed", run("fft_timed", n, stim, timing=t, interval=c["input_every"])))
        for i, (name, r) in enumerate(lanes):
            y = 1 - i
            t0 = r["in_cycle"][0]
            for cycles, dy, alpha in ((r["in_cycle"], 0.17, 0.35), (r["out_cycle"], -0.17, 1.0)):
                for k in range(blocks):
                    cyc = np.sort(cycles[k * n:(k + 1) * n] - t0)
                    # one bar per unbroken run of samples (a block can stall part-way)
                    for seg in np.split(cyc, np.where(np.diff(cyc) > 1)[0] + 1):
                        ax.barh(y + dy, seg[-1] + 1 - seg[0], left=seg[0], height=0.3,
                                color=BLOCK_COLOR[k], alpha=alpha, linewidth=0)
        ax.set_yticks([1, 0], [lanes[0][0], lanes[1][0]], fontsize=8)
        ax.set_ylim(-0.55, 1.55)
        ax.set_title(f"{label(ref)}, and FFTTimed with T1={t[0]}, T2={t[1]}, T3={t[2]}",
                     fontsize=9, fontweight="normal")
        ax.xaxis.grid(True); ax.set_axisbelow(True)
    axs[0].set_xlim(left=0)
    axs[-1].set_xlabel("Clock cycle")
    handles = [plt.Rectangle((0, 0), 1, 1, color=c) for c in BLOCK_COLOR]
    handles += [plt.Rectangle((0, 0), 1, 1, color="#666666", alpha=0.35), plt.Rectangle((0, 0), 1, 1, color="#666666")]
    fig.legend(handles, [f"Block {k}" for k in range(blocks)] + ["Input (light)", "Output (solid)"],
               loc="upper right", ncol=5, fontsize=8)
    fig.suptitle(f"Data Flow, N={n}",
                 x=0.01, ha="left", fontweight="bold", fontsize=10, y=0.955)
    fig.tight_layout(rect=(0, 0, 1, 0.93))
    save(fig, f"timeline_n{n}.png")


# --------------------------------------------------------------------------- 3. speed
def speed():
    """Wall-clock time for the same number of samples through every model."""
    print("== 3. speed")
    rows = []
    for n in SIZES:
        for m in MODELS:
            if not exists(m, n):
                continue
            if MODELS[m][2] == "core":    # one job with all samples
                stim, repeat = stimulus(n, SPEED_SAMPLES // n, seed=7), 1
            else:                         # a 64-block file sent repeatedly
                stim, repeat = stimulus(n, 64, seed=7), max(1, SPEED_SAMPLES // (64 * n))
            results = [run(m, n, stim, repeat=repeat, log=False) for _ in range(SPEED_RUNS)]
            wall = statistics.median(r["wall_s"] for r in results)
            r = results[0]
            row = {"N": n, "model": m, "level": MODELS[m][2], "samples": int(r["samples"]),
                   "sim_cycles": int(r["sim_cycles"]), "wall_s": round(wall, 4),
                   "samples_per_s": round(r["samples"] / wall),
                   "cycles_per_sample": round(r["sim_cycles"] / r["samples"], 2),
                   "fft_math_share_pct": round(100 * statistics.median(x["math_wall_s"] for x in results) / wall, 1)
                   if m == "fft_timed" else ""}
            rows.append(row)
            print(f"  N={n:5d} {m:15s} {row['samples_per_s']:>11,} samples/s")
    save_csv("speed.csv", rows)
    plot_speed(rows)


def plot_speed(rows):
    fig, axs = plt.subplots(1, 2, figsize=(10, 4), sharey=True)
    panels = ((axs[0], "(a) FFT engines", ("fft_timed", "r2dif", "dblclockfft", "r22sdf", "fft_accel")),
              (axs[1], "(b) Whole Cores (AXI + DMA + FFT)", ("abstract_core", "r2dif_core")))
    for ax, title, members in panels:
        for m in members:
            pts = sorted((r["N"], r["samples_per_s"]) for r in rows if r["model"] == m)
            ax.plot(*zip(*pts), "-o", color=color(m), lw=2, ms=5)
            ax.annotate(short(m), pts[-1], xytext=(6, 0), textcoords="offset points",
                        va="center", fontsize=8, color=INK)
        ax.set_xscale("log", base=2); ax.set_yscale("log")
        ax.set_xticks(SIZES, [str(s) for s in SIZES]); ax.minorticks_off()
        ax.set_xlim(SIZES[0] / 1.3, SIZES[-1] * 4)
        ax.set_xlabel("FFT size N"); ax.set_title(title, fontsize=9, fontweight="normal")
        ax.grid(True); ax.set_axisbelow(True)
    axs[0].set_ylabel("Samples simulated per second")
    fig.suptitle("Simulation speed: samples simulated per second (higher is faster)", x=0.01, ha="left", fontweight="bold", fontsize=10)
    fig.tight_layout(rect=(0, 0, 1, 0.93))
    family_legend(fig)
    save(fig, "speed.png")


if __name__ == "__main__":
    parts = sys.argv[1:] or ["accuracy", "timing", "speed"]
    if parts == ["plots"]:
        plot_accuracy(load_csv("accuracy.csv"))
        plot_timing(load_csv("timing.csv"))
        plot_speed(load_csv("speed.csv"))
    for part in ("accuracy", "timing", "speed"):
        if part in parts:
            globals()[part]()
    print("results in", RESULTS)
