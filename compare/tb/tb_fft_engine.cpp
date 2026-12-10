/*
 * tb_fft_engine.cpp
 *
 * Drives one SystemC FFT engine on its own (no DMA, no memory). Built twice:
 *   default         -> FFTTimed<N>, the abstract engine (../src/fft_timed.h)
 *   -DR2DIF_ENGINE  -> FFT<N> of the R2DIF model: a pipeline of log2(N) radix-2
 *                      decimation-in-frequency stages (models/r2dif/src/fft.h)
 * Both have the same ports: clk, rst_n, In<complex_t> in_data, Out<complex_t> out_data.
 *
 * The source offers a new sample every `interval` clocks (1 = as fast as the
 * engine accepts). The R2DIF pipeline only pushes a block out while the next
 * block comes in, so after the stimulus the source keeps sending zeros.
 * The sink is always ready. R2DIF outputs are bit-reversed; they are saved in
 * natural bin order, each with the cycle it came out on.
 *
 * usage: tb_fft_engine <stimulus.txt> <output.csv|none> <repeat> [T1 T2 T3 [interval]]
 *   T1 T2 T3 and interval only apply to FFTTimed.
 * N is set at compile time with -DFFT_N=<N>.
 */
#include <systemc.h>
#include <connections/connections.h>
#include <vector>
#include "stimulus_io.h"
#ifdef R2DIF_ENGINE
#include "fft.h"
template<int N> using Engine = FFT<N>;
#else
#include "fft_timed.h"
template<int N> using Engine = FFTTimed<N>;
#endif

#ifndef FFT_N
#define FFT_N 16
#endif

using namespace Connections;

static long cycle_now() { return (long)(sc_time_stamp().to_seconds() * 1e9 + 0.5); }

SC_MODULE(TbFftEngine) {
    sc_clock clk;
    sc_signal<bool> rst_n;
    Combinational<complex_t> in_chan;
    Combinational<complex_t> out_chan;
    Engine<FFT_N> fft;

    const Stimulus& stim;
    RunLog& log;
    int repeat;
    int interval;
    long outputs = 0;

    SC_HAS_PROCESS(TbFftEngine);
    TbFftEngine(sc_module_name name, const Stimulus& s, RunLog& l, int rep, int intv)
        : sc_module(name), clk("clk", 1, SC_NS), rst_n("rst_n"), in_chan("in_chan"),
          out_chan("out_chan"), fft("fft"), stim(s), log(l), repeat(rep), interval(intv)
    {
        fft.clk(clk);
        fft.rst_n(rst_n);
        fft.in_data(in_chan);
        fft.out_data(out_chan);
        SC_THREAD(reset_thread);
        SC_THREAD(source);
        sensitive << clk.posedge_event();
        SC_THREAD(sink);
        sensitive << clk.posedge_event();
    }

    void reset_thread() {
        rst_n.write(false);
        wait(3, SC_NS);
        rst_n.write(true);
    }

    void source() {
        in_chan.ResetWrite();
        wait();
        while (!rst_n.read()) wait();
        const long t0 = cycle_now();
        long last = -1000000;
        for (int r = 0; r < repeat; ++r) {
            for (long k = 0; k < stim.size(); ++k) {
                // never offer a sample earlier than `interval` clocks after the last one
                while (cycle_now() - 1 - t0 < last + interval) wait();
                in_chan.Push(complex_t((double)stim.re[k], (double)stim.im[k]));
                last = cycle_now() - 1 - t0;
                log.in(last);
            }
        }
#ifdef R2DIF_ENGINE
        while (true) in_chan.Push(complex_t(0.0, 0.0));   // flush the pipeline
#else
        while (true) wait();
#endif
    }

    void sink() {
        out_chan.ResetRead();
        wait();
        while (!rst_n.read()) wait();
        const long t0 = cycle_now();
        const int bits = log2_int(FFT_N);
        std::vector<complex_t> blk(FFT_N);
        std::vector<long> blk_cycle(FFT_N);
        while (outputs < stim.size() * repeat) {
            complex_t v = out_chan.Pop();
            const long c = cycle_now() - 1 - t0;
#ifdef R2DIF_ENGINE
            const int pos = (int)(outputs % FFT_N);
            const unsigned bin = bit_reverse((unsigned)pos, bits);
            blk[bin] = v;
            blk_cycle[bin] = c;
            if (pos == FFT_N - 1)
                for (int b = 0; b < FFT_N; ++b) log.out(blk_cycle[b], blk[b].real, blk[b].imag);
#else
            (void)bits;
            log.out(c, v.real, v.imag);
#endif
            ++outputs;
        }
        sc_stop();
    }
};

int sc_main(int argc, char* argv[]) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <stimulus.txt> <output.csv|none> <repeat> [T1 T2 T3 [interval]]\n", argv[0]);
        return 2;
    }
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_WARNING, SC_DO_NOTHING);

    Stimulus stim = read_stimulus(argv[1]);
    if (stim.n != FFT_N) {
        std::fprintf(stderr, "stimulus is for N=%d, testbench built for N=%d\n", stim.n, FFT_N);
        return 2;
    }
    RunLog log(argv[2]);
    const int repeat = std::atoi(argv[3]);
    const int interval = argc > 7 ? std::max(1, std::atoi(argv[7])) : 1;

    TbFftEngine* tb = new TbFftEngine("tb", stim, log, repeat, interval);
#ifndef R2DIF_ENGINE
    if (argc > 6) tb->fft.set_timing_parameters(std::atoi(argv[4]), std::atoi(argv[5]), std::atoi(argv[6]));
#endif

    auto t0 = Clock::now();
    sc_start();
    const double wall = seconds_since(t0);

    // FFTTimed only: time its FFT math alone, to see how much of the run time is
    // arithmetic rather than simulation.
    double math_wall = 0.0;
#ifndef R2DIF_ENGINE
    if (!log.enabled()) {
        std::vector<complex_t> in(FFT_N), out(FFT_N);
        auto m0 = Clock::now();
        for (int r = 0; r < repeat; ++r)
            for (int b = 0; b < stim.blocks; ++b) {
                for (int k = 0; k < FFT_N; ++k)
                    in[k] = complex_t((double)stim.re[b * FFT_N + k], (double)stim.im[b * FFT_N + k]);
                FFTTimed<FFT_N>::compute_fft(in, out);
            }
        math_wall = seconds_since(m0);
    }
#endif

    log.save();
    print_result({{"samples", (double)tb->outputs}, {"sim_cycles", (double)cycle_now()},
                  {"wall_s", wall}, {"math_wall_s", math_wall}});
    return 0;
}
