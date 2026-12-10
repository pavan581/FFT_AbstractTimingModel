/*
 * tb_core_compare.cpp
 *
 * Whole-Core comparison: memory -> AXI read -> DMA -> FFT -> DMA -> AXI write -> memory.
 *
 * The abstract model and the R2DIF model have a Core with the same ports
 * (start, base_addr, num_samples, busy, done, AXI read/write master), so this
 * one testbench drives either of them. It is compiled twice; the include path
 * picks the model:
 *   -I../src               -> Abstract Core (DMA + FFTTimed)
 *   -Imodels/r2dif/src     -> R2DIF Core (DMA + pipeline of radix-2 DIF stages), -DR2DIF_CORE
 * Both builds use the same AXI memory (src/memory.h of this repo), so the only
 * difference is the Core itself.
 *
 * Flow: load all samples into memory, raise start, wait for done, read the
 * results back. Each Core uses its own pack/unpack functions, i.e. its own
 * memory word format. The cycle count is start -> done.
 *
 * usage: tb_core_compare <stimulus.txt> <output.csv|none> [T1 T2 T3]
 *   T1 T2 T3 only apply to the Abstract Core.
 * Build flags: -DCORE_N=<N>, and -DR2DIF_CORE for the R2DIF build.
 */
#include <systemc.h>
#include <axi/axi4.h>
#include <connections/connections.h>
#include "core.h"
#include "../../src/memory.h"
#include "stimulus_io.h"

#ifndef CORE_N
#define CORE_N 16
#endif

typedef axi::cfg::standard AxiCfg;      // 64-bit data bus, as in both projects' tests
static const unsigned MEM_WORDS = 1u << 20;

#ifdef R2DIF_CORE
// The R2DIF Core writes results starting N words after the input, in bit-reversed order
static long output_word(long total, long b, long k) { (void)total; return CORE_N + b * CORE_N + bit_reverse((unsigned)k, log2_int(CORE_N)); }
#else
// The Abstract Core writes results right after the (padded) input, in natural order
static long output_word(long total, long b, long k) { return total + b * CORE_N + k; }
#endif

static long cycle_now() { return (long)(sc_time_stamp().to_seconds() * 1e9 + 0.5); }

SC_MODULE(TbCore) {
    sc_clock clk;
    sc_signal<bool> rst_n;
    sc_signal<bool> start, busy, done;
    sc_signal<sc_uint<AxiCfg::addrWidth>> base_addr;
    sc_signal<int> num_samples;
    typename axi::axi4<AxiCfg>::read::template chan<> read_chan;
    typename axi::axi4<AxiCfg>::write::template chan<> write_chan;

    Memory<MEM_WORDS, AxiCfg> mem;
    Core<CORE_N, AxiCfg> core;

    const Stimulus& stim;
    RunLog& log;
    long cycles = 0;

    SC_HAS_PROCESS(TbCore);
    TbCore(sc_module_name name, const Stimulus& s, RunLog& l)
        : sc_module(name), clk("clk", 1, SC_NS), rst_n("rst_n"), start("start"), busy("busy"),
          done("done"), base_addr("base_addr"), num_samples("num_samples"),
          read_chan("read_chan"), write_chan("write_chan"), mem("mem"), core("core"), stim(s), log(l)
    {
        mem.clk(clk);
        mem.rst_n(rst_n);
        mem.read_port(read_chan);
        mem.write_port(write_chan);

        core.clk(clk);
        core.rst_n(rst_n);
        core.start(start);
        core.base_addr(base_addr);
        core.num_samples(num_samples);
        core.busy(busy);
        core.done(done);
        core.mem_read_port(read_chan);
        core.mem_write_port(write_chan);

        SC_THREAD(run);
        sensitive << clk.posedge_event();
    }

    void run() {
        rst_n.write(false);
        start.write(false);
        base_addr.write(0);
        num_samples.write(0);
        wait(5);
        rst_n.write(true);
        wait(2);

        const long total = stim.size();
        for (long i = 0; i < total; ++i) {
            mem.write_word(i, pack_complex<AxiCfg>(complex_t((double)stim.re[i], (double)stim.im[i])));
        }

        num_samples.write((int)total);
        start.write(true);
        const long t_start = cycle_now();
        do { wait(); } while (!done.read());
        cycles = cycle_now() - t_start;
        start.write(false);
        wait(2);

        for (long b = 0; b < stim.blocks; ++b)
            for (long k = 0; k < CORE_N; ++k) {
                complex_t v = unpack_complex<AxiCfg>(mem.read_word(output_word(total, b, k)));
                log.out(cycles, v.real, v.imag);
            }
        sc_stop();
    }
};

int sc_main(int argc, char* argv[]) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <stimulus.txt> <output.csv|none> [T1 T2 T3]\n", argv[0]);
        return 2;
    }
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_WARNING, SC_DO_NOTHING);

    Stimulus stim = read_stimulus(argv[1]);
    if (stim.n != CORE_N) {
        std::fprintf(stderr, "stimulus is for N=%d, testbench built for N=%d\n", stim.n, CORE_N);
        return 2;
    }
    if (2 * stim.size() + CORE_N > (long)MEM_WORDS) {
        std::fprintf(stderr, "stimulus too large for the %u-word memory\n", MEM_WORDS);
        return 2;
    }
    RunLog log(argv[2]);

    TbCore* tb = new TbCore("tb", stim, log);  // on the heap: the memory array is large
#ifndef R2DIF_CORE
    if (argc >= 6) tb->core.set_timing_parameters(std::atoi(argv[3]), std::atoi(argv[4]), std::atoi(argv[5]));
#endif

    // The R2DIF model prints progress messages; keep them out of the timing
    std::fflush(stdout);
    std::streambuf* saved = std::cout.rdbuf(nullptr);
    auto t0 = Clock::now();
    sc_start();
    const double wall = seconds_since(t0);
    std::cout.rdbuf(saved);
    std::cout.clear();

    log.save();
    print_result({{"samples", (double)stim.size()}, {"cycles", (double)tb->cycles},
                  {"sim_cycles", (double)cycle_now()}, {"wall_s", wall}});
    return 0;
}
