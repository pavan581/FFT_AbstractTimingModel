/*
 * stimulus_io.h
 *
 * Shared by all comparison testbenches:
 *   - read_stimulus(): reads the input file made by scripts/run_compare.py
 *       line 1 : "<N> <blocks>"
 *       then   : "<re> <im>" per sample (integers)
 *   - RunLog: records when each input was accepted and each output appeared,
 *     and saves it as one CSV:  dir,cycle,re,im   (dir = in | out)
 *   - print_result(): prints one "RESULT key=value ..." line that
 *     scripts/run_compare.py reads (cycles, wall-clock time, ...)
 *
 * Every testbench takes:  <stimulus.txt> <output.csv | none> [model options]
 * "none" turns logging off, used for the simulation-speed runs.
 */
#ifndef STIMULUS_IO_H
#define STIMULUS_IO_H

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

struct Stimulus {
    int n = 0;
    int blocks = 0;
    std::vector<long> re, im;
    long size() const { return (long)re.size(); }
};

inline Stimulus read_stimulus(const std::string& path) {
    Stimulus s;
    std::ifstream f(path);
    if (!f) {
        std::fprintf(stderr, "cannot open %s\n", path.c_str());
        std::exit(2);
    }
    f >> s.n >> s.blocks;
    long r, i;
    while (f >> r >> i) {
        s.re.push_back(r);
        s.im.push_back(i);
    }
    if (s.size() != (long)s.n * s.blocks) {
        std::fprintf(stderr, "%s: expected %d samples, found %ld\n", path.c_str(), s.n * s.blocks, s.size());
        std::exit(2);
    }
    return s;
}

class RunLog {
public:
    explicit RunLog(const std::string& csv_path) : path_(csv_path), enabled_(csv_path != "none") {}

    bool enabled() const { return enabled_; }
    void in(long cycle) {
        if (enabled_) rows_.push_back({'i', cycle, 0.0, 0.0});
    }
    void out(long cycle, double re, double im) {
        checksum_ += re + 0.5 * im;  // keeps the output "used" in speed runs
        if (enabled_) rows_.push_back({'o', cycle, re, im});
    }
    double checksum() const { return checksum_; }

    void save() const {
        if (!enabled_) return;
        FILE* f = std::fopen(path_.c_str(), "w");
        std::fprintf(f, "dir,cycle,re,im\n");
        for (const Row& r : rows_)
            std::fprintf(f, "%s,%ld,%.17g,%.17g\n", r.dir == 'i' ? "in" : "out", r.cycle, r.re, r.im);
        std::fclose(f);
    }

private:
    struct Row { char dir; long cycle; double re, im; };
    std::string path_;
    bool enabled_;
    std::vector<Row> rows_;
    double checksum_ = 0.0;
};

inline void print_result(const std::vector<std::pair<std::string, double>>& values) {
    std::printf("RESULT");
    for (const auto& kv : values) std::printf(" %s=%.10g", kv.first.c_str(), kv.second);
    std::printf("\n");
}

using Clock = std::chrono::steady_clock;
inline double seconds_since(Clock::time_point t0) {
    return std::chrono::duration<double>(Clock::now() - t0).count();
}

// Sign-extend the low `bits` bits of v (RTL outputs are two's complement)
inline long sign_extend(unsigned long long v, int bits) {
    const unsigned long long m = 1ULL << (bits - 1);
    if (bits < 64) v &= (1ULL << bits) - 1;
    return (long)((v ^ m) - m);
}

inline unsigned bit_reverse(unsigned k, int bits) {
    unsigned r = 0;
    for (int b = 0; b < bits; ++b) r |= ((k >> b) & 1u) << (bits - 1 - b);
    return r;
}

inline int log2_int(int n) {
    int b = 0;
    while ((1 << b) < n) ++b;
    return b;
}

#endif  // STIMULUS_IO_H
