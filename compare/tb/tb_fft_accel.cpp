/*
 * tb_fft_accel.cpp
 *
 * Verilator testbench for fft_core from fft-accelerator-fpga
 * (github.com/Amr-Khaled-Amein/fft-accelerator-fpga, MIT): a memory-based
 * radix-2 FFT with one butterfly unit working in place on an internal RAM.
 * Outputs are scaled by 1/N.
 *
 * Per block, as the core's interface requires:
 *   load    : write N samples, one per clock (in_we, in_addr)
 *   start   : one-clock pulse
 *   compute : wait for the done pulse
 *   unload  : read N results, one per clock (out_addr); data comes one clock later
 * The next block can only be loaded after the unload, since the RAM is shared.
 *
 * Build flags: -DACCEL_N=<N> -DACCEL_W=<bits>
 * usage: tb_fft_accel <stimulus.txt> <output.csv|none> <repeat>
 */
#include <cstdint>
#include <verilated.h>
#include "Vfft_core.h"
#include "stimulus_io.h"

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <stimulus.txt> <output.csv|none> <repeat>\n", argv[0]);
        return 2;
    }
    Stimulus stim = read_stimulus(argv[1]);
    if (stim.n != ACCEL_N) {
        std::fprintf(stderr, "stimulus is for N=%d, core is N=%d\n", stim.n, ACCEL_N);
        return 2;
    }
    RunLog log(argv[2]);
    const long blocks = (long)stim.blocks * std::atoi(argv[3]);
    const uint32_t mask = (1u << ACCEL_W) - 1;

    Vfft_core* dut = new Vfft_core;
    long c = 0;
    // one clock cycle: settle the inputs, then rising edge, then falling edge
    auto tick = [&]() { dut->eval(); dut->clk = 1; dut->eval(); dut->clk = 0; dut->eval(); ++c; };

    dut->clk = 0; dut->rst = 1; dut->in_we = 0; dut->start = 0; dut->out_addr = 0;
    dut->eval();
    for (int k = 0; k < 4; ++k) { dut->clk = 1; dut->eval(); dut->clk = 0; dut->eval(); }
    dut->rst = 0; dut->eval();

    long got = 0;
    auto t0 = Clock::now();
    for (long b = 0; b < blocks; ++b) {
        const long base = (b % stim.blocks) * ACCEL_N;
        for (int k = 0; k < ACCEL_N; ++k) {                       // load
            dut->in_we = 1;
            dut->in_addr = (uint32_t)k;
            dut->in_re = (uint32_t)stim.re[base + k] & mask;
            dut->in_im = (uint32_t)stim.im[base + k] & mask;
            log.in(c);
            tick();
        }
        dut->in_we = 0;
        dut->start = 1; tick(); dut->start = 0;                   // start
        while (!dut->done) {                                      // compute
            tick();
            if (c > 64L * ACCEL_N * 16 * (b + 1)) {
                std::fprintf(stderr, "done never came\n");
                return 1;
            }
        }
        for (int k = 0; k < ACCEL_N; ++k) {                       // unload
            dut->out_addr = (uint32_t)k;
            tick();
            log.out(c - 1, (double)sign_extend(dut->out_re, ACCEL_W), (double)sign_extend(dut->out_im, ACCEL_W));
            ++got;
        }
    }
    const double wall = seconds_since(t0);
    dut->final();
    delete dut;
    log.save();
    print_result({{"samples", (double)got}, {"sim_cycles", (double)c}, {"wall_s", wall}});
    return 0;
}
