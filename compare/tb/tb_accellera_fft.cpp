/*
 * tb_accellera_fft.cpp
 *
 * Drives the FFT example that ships with SystemC (examples/sysc/fft, Apache-2.0):
 * a 16-point radix-2 FFT, in a floating-point version (fft_flpt) and a 16-bit
 * fixed-point version (fft_fxpt). The example's own fft.cpp/fft.h are compiled
 * in; only its source and sink are replaced, so it reads the shared stimulus file.
 * The source and sink use the example's 4-phase handshake
 * (data_req/data_valid in, data_ready/data_ack out).
 *
 * Build with -DACCELLERA_FXPT for the fixed-point version.
 * usage: tb_accellera_fft <stimulus.txt> <output.csv|none> <repeat>
 */
#include <systemc.h>
#include <iostream>
#include <sstream>
#include "fft.h"
#include "stimulus_io.h"

#ifdef ACCELLERA_FXPT
typedef sc_int<16> sample_t;
#else
typedef float sample_t;
#endif

static long cycle_now() { return (long)(sc_time_stamp().to_seconds() * 1e9 + 0.5); }

SC_MODULE(Source) {
    sc_in<bool> data_req;
    sc_out<sample_t> out_real, out_imag;
    sc_out<bool> data_valid;
    sc_in_clk CLK;
    const Stimulus* stim = nullptr;
    RunLog* log = nullptr;
    int repeat = 1;

    SC_CTOR(Source) { SC_CTHREAD(entry, CLK.pos()); }

    void entry() {
        data_valid.write(false);
        for (int r = 0; r < repeat; ++r)
            for (long k = 0; k < stim->size(); ++k) {
                do { wait(); } while (!(data_req == true));
                out_real.write((sample_t)stim->re[k]);
                out_imag.write((sample_t)stim->im[k]);
                data_valid.write(true);
                log->in(cycle_now());
                do { wait(); } while (!(data_req == false));
                data_valid.write(false);
                wait();
            }
        while (true) wait();
    }
};

SC_MODULE(Sink) {
    sc_in<bool> data_ready;
    sc_out<bool> data_ack;
    sc_in<sample_t> in_real, in_imag;
    sc_in_clk CLK;
    RunLog* log = nullptr;
    long expected = 0, received = 0;

    SC_CTOR(Sink) { SC_CTHREAD(entry, CLK.pos()); }

    void entry() {
        data_ack.write(false);
        while (received < expected) {
            do { wait(); } while (!(data_ready == true));
            log->out(cycle_now(), (double)in_real.read(), (double)in_imag.read());
            ++received;
            data_ack.write(true);
            do { wait(); } while (!(data_ready == false));
            data_ack.write(false);
        }
        sc_stop();
        while (true) wait();
    }
};

int sc_main(int argc, char* argv[]) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <stimulus.txt> <output.csv|none> <repeat>\n", argv[0]);
        return 2;
    }
    sc_report_handler::set_actions(SC_INFO, SC_DO_NOTHING);
    sc_report_handler::set_actions(SC_WARNING, SC_DO_NOTHING);

    Stimulus stim = read_stimulus(argv[1]);
    if (stim.n != 16) {
        std::fprintf(stderr, "the Accellera example only supports N=16\n");
        return 2;
    }
    RunLog log(argv[2]);
    const int repeat = std::atoi(argv[3]);

    sc_signal<sample_t> in_real, in_imag, out_real, out_imag;
    sc_signal<bool> data_valid, data_ack, data_req, data_ready;
    sc_clock clock("CLOCK", 1, SC_NS, 0.5, 0.0, SC_NS);

    fft dut("FFTPROCESS");
    dut.in_real(in_real);   dut.in_imag(in_imag);
    dut.data_valid(data_valid); dut.data_ack(data_ack);
    dut.out_real(out_real); dut.out_imag(out_imag);
    dut.data_req(data_req); dut.data_ready(data_ready);
    dut.CLK(clock);

    Source src("SOURCE");
    src.data_req(data_req); src.out_real(in_real); src.out_imag(in_imag);
    src.data_valid(data_valid); src.CLK(clock);
    src.stim = &stim; src.log = &log; src.repeat = repeat;

    Sink snk("SINK");
    snk.data_ready(data_ready); snk.data_ack(data_ack);
    snk.in_real(out_real); snk.in_imag(out_imag); snk.CLK(clock);
    snk.log = &log; snk.expected = stim.size() * repeat;

    // The example prints a progress line per block; keep it out of the timing
    std::ostringstream discard;
    std::streambuf* saved = std::cout.rdbuf(discard.rdbuf());
    auto t0 = Clock::now();
    sc_start();
    const double wall = seconds_since(t0);
    std::cout.rdbuf(saved);

    log.save();
    print_result({{"samples", (double)snk.received}, {"sim_cycles", (double)cycle_now()}, {"wall_s", wall}});
    return 0;
}
