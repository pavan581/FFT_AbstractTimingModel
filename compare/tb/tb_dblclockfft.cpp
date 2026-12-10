/*
 * tb_dblclockfft.cpp
 *
 * Verilator testbench for dblclockfft (github.com/ZipCPU/dblclockfft, LGPLv3),
 * a generated pipelined FFT in Verilog. It takes one sample per clock and
 * gives one output per clock in natural order. A new frame starts at o_sync.
 *
 * The stimulus is fed first, then zeros until all outputs have come out.
 * N and the bit widths come from the generated fftsize.h.
 * Run it from the core's build folder: the core loads its twiddle .hex files from there.
 *
 * usage: tb_dblclockfft <stimulus.txt> <output.csv|none> <repeat>
 */
#include <cstdint>
#include <verilated.h>
#include "Vfftmain.h"
#include "fftsize.h"
#include "stimulus_io.h"

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <stimulus.txt> <output.csv|none> <repeat>\n", argv[0]);
        return 2;
    }
    Stimulus stim = read_stimulus(argv[1]);
    if (stim.n != FFT_SIZE) {
        std::fprintf(stderr, "stimulus is for N=%d, core is N=%d\n", stim.n, FFT_SIZE);
        return 2;
    }
    RunLog log(argv[2]);
    const long total = stim.size() * std::atoi(argv[3]);
    const uint64_t mask = (1ULL << FFT_IWIDTH) - 1;

    Vfftmain* dut = new Vfftmain;
    dut->i_clk = 0; dut->i_ce = 0; dut->i_sample = 0; dut->i_reset = 1;
    dut->eval();
    for (int k = 0; k < 4; ++k) { dut->i_clk = 1; dut->eval(); dut->i_clk = 0; dut->eval(); }
    dut->i_reset = 0;

    long fed = 0, got = 0, c = 0;
    bool started = false;
    const long timeout = total + 8L * FFT_SIZE + 10000;

    auto t0 = Clock::now();
    for (; got < total && c < timeout; ++c) {
        long re = 0, im = 0;
        if (fed < total) {
            re = stim.re[fed % stim.size()];
            im = stim.im[fed % stim.size()];
            log.in(c);
            ++fed;
        }
        dut->i_ce = 1;
        dut->i_sample = (uint32_t)((((uint64_t)re & mask) << FFT_IWIDTH) | ((uint64_t)im & mask));
        dut->eval();                     // let the new inputs settle before the clock edge
        dut->i_clk = 1; dut->eval();
        if (dut->o_sync) started = true;
        if (started) {
            uint64_t o = dut->o_result;
            log.out(c, (double)sign_extend(o >> FFT_OWIDTH, FFT_OWIDTH), (double)sign_extend(o, FFT_OWIDTH));
            ++got;
        }
        dut->i_clk = 0; dut->eval();
    }
    const double wall = seconds_since(t0);
    dut->final();
    delete dut;
    if (got < total) {
        std::fprintf(stderr, "timeout: got %ld of %ld outputs\n", got, total);
        return 1;
    }
    log.save();
    print_result({{"samples", (double)got}, {"sim_cycles", (double)c}, {"wall_s", wall}});
    return 0;
}
