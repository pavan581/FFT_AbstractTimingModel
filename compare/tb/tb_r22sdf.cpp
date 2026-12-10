/*
 * tb_r22sdf.cpp
 *
 * Verilator testbench for r22sdf (github.com/nanamake/r22sdf, MIT), a
 * hand-written pipelined radix-2^2 FFT ("single-path delay feedback").
 * One sample per clock in, one per clock out, outputs scaled by 1/N and in
 * bit-reversed order. The repo ships N=64 and N=128 (16-bit) and N=1024 (32-bit).
 * The 16-bit input samples are shifted up to the top of the 32-bit datapath,
 * so the 32-bit version uses its full width.
 *
 * The stimulus is fed first, then zeros until all outputs have come out.
 * Each output block is saved in natural bin order with the cycle it appeared on.
 *
 * Build flags: -DR22_N=<N> -DR22_WIDTH=<bits>
 * usage: tb_r22sdf <stimulus.txt> <output.csv|none> <repeat>
 */
#include <cstdint>
#include <vector>
#include <verilated.h>
#include "VFFT.h"
#include "stimulus_io.h"

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <stimulus.txt> <output.csv|none> <repeat>\n", argv[0]);
        return 2;
    }
    Stimulus stim = read_stimulus(argv[1]);
    if (stim.n != R22_N) {
        std::fprintf(stderr, "stimulus is for N=%d, core is N=%d\n", stim.n, R22_N);
        return 2;
    }
    RunLog log(argv[2]);
    const long total = stim.size() * std::atoi(argv[3]);
    const uint64_t mask = (R22_WIDTH >= 64) ? ~0ULL : ((1ULL << R22_WIDTH) - 1);
    const int bits = log2_int(R22_N);
    const int shift = R22_WIDTH - 16;   // input samples are 16-bit

    VFFT* dut = new VFFT;
    dut->clock = 0; dut->di_en = 0; dut->di_re = 0; dut->di_im = 0; dut->reset = 1;
    dut->eval();
    for (int k = 0; k < 4; ++k) { dut->clock = 1; dut->eval(); dut->clock = 0; dut->eval(); }
    dut->reset = 0; dut->eval();

    std::vector<double> blk_re(R22_N), blk_im(R22_N);
    std::vector<long> blk_cycle(R22_N);
    long fed = 0, got = 0, c = 0;
    int pos = 0;
    const long timeout = total + 8L * R22_N + 10000;

    auto t0 = Clock::now();
    for (; got < total && c < timeout; ++c) {
        long re = 0, im = 0;
        if (fed < total) {
            re = stim.re[fed % stim.size()] * (1L << shift);
            im = stim.im[fed % stim.size()] * (1L << shift);
            log.in(c);
            ++fed;
        }
        dut->di_en = 1;
        dut->di_re = (uint32_t)((uint64_t)re & mask);
        dut->di_im = (uint32_t)((uint64_t)im & mask);
        dut->eval();                     // let the new inputs settle before the clock edge
        dut->clock = 1; dut->eval();
        if (dut->do_en) {
            const unsigned bin = bit_reverse((unsigned)pos, bits);
            blk_re[bin] = (double)sign_extend(dut->do_re, R22_WIDTH);
            blk_im[bin] = (double)sign_extend(dut->do_im, R22_WIDTH);
            blk_cycle[bin] = c;
            if (++pos == R22_N) {
                for (int b = 0; b < R22_N; ++b) log.out(blk_cycle[b], blk_re[b], blk_im[b]);
                got += R22_N;
                pos = 0;
            }
        }
        dut->clock = 0; dut->eval();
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
