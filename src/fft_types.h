/*
 * fft_types.h
 *
 * Complex data type and AXI4 streaming conversion utilities for FFT Abstract Model.
 */

#ifndef FFT_TYPES_H
#define FFT_TYPES_H

#include <systemc.h>
#include <complex>
#include <cmath>
#include <iostream>
#include <iomanip>
#include <cstdint>
#include <cstring>
#include <auto_gen_fields.h>

using namespace sc_core;

// Complex number structure compatible with SystemC tracing and MatchLib serialization
struct complex_t {
    double real;
    double imag;

    complex_t(double r = 0.0, double i = 0.0) : real(r), imag(i) {}

    // Basic arithmetic operators
    complex_t operator+(const complex_t& o) const {
        return complex_t(real + o.real, imag + o.imag);
    }

    complex_t operator-(const complex_t& o) const {
        return complex_t(real - o.real, imag - o.imag);
    }

    complex_t operator*(const complex_t& o) const {
        return complex_t(
            real * o.real - imag * o.imag,
            real * o.imag + imag * o.real
        );
    }

    double magnitude() const {
        return std::sqrt(real * real + imag * imag);
    }

    // Auto-generation macro for field tracing and Matchlib marshaling
    AUTO_GEN_FIELD_METHODS_V2(complex_t, (real, imag))
};

// Stream input operator
inline std::istream& operator>>(std::istream& is, complex_t& c) {
    is >> c.real >> c.imag;
    return is;
}

// ---------------------------------------------------------------------------
// AXI bus word format for complex samples
//
//   64-bit data bus: [63:32] = real, [31:0] = imag, each an IEEE-754 binary32
//                    float. Integers up to 2^24 are exact; FFT outputs keep
//                    ~7 significant digits (no rounding to integer).
//   32-bit data bus: [31:16] = real, [15:0] = imag, each a signed 16-bit
//                    integer (rounded, saturated to [-32768, 32767]).
// ---------------------------------------------------------------------------

inline uint32_t float_to_bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

inline float bits_to_float(uint32_t u) {
    float f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

inline int16_t saturate_int16(double v) {
    double r = std::round(v);
    if (r > 32767.0) return 32767;
    if (r < -32768.0) return -32768;
    return static_cast<int16_t>(r);
}

// Convert complex numbers into packed AXI bus words
template<typename AxiCfg>
inline sc_uint<AxiCfg::dataWidth> pack_complex(double r, double i) {
    static_assert(AxiCfg::dataWidth == 64 || AxiCfg::dataWidth == 32,
                  "pack_complex supports 32- or 64-bit AXI data buses only");
    sc_uint<AxiCfg::dataWidth> res = 0;
    if (AxiCfg::dataWidth == 64) {
        res.range(63, 32) = float_to_bits(static_cast<float>(r));
        res.range(31, 0) = float_to_bits(static_cast<float>(i));
    } else {
        res.range(31, 16) = static_cast<uint16_t>(saturate_int16(r));
        res.range(15, 0) = static_cast<uint16_t>(saturate_int16(i));
    }
    return res;
}

template<typename AxiCfg>
inline sc_uint<AxiCfg::dataWidth> pack_complex(const complex_t& val) {
    return pack_complex<AxiCfg>(val.real, val.imag);
}

// Unpack AXI bus words into complex numbers
template<typename AxiCfg>
inline complex_t unpack_complex(sc_uint<AxiCfg::dataWidth> raw) {
    static_assert(AxiCfg::dataWidth == 64 || AxiCfg::dataWidth == 32,
                  "unpack_complex supports 32- or 64-bit AXI data buses only");
    if (AxiCfg::dataWidth == 64) {
        float r = bits_to_float(static_cast<uint32_t>(raw.range(63, 32).to_uint()));
        float i = bits_to_float(static_cast<uint32_t>(raw.range(31, 0).to_uint()));
        return complex_t(static_cast<double>(r), static_cast<double>(i));
    } else {
        int16_t r = static_cast<int16_t>(raw.range(31, 16).to_uint());
        int16_t i = static_cast<int16_t>(raw.range(15, 0).to_uint());
        return complex_t(static_cast<double>(r), static_cast<double>(i));
    }
}

// Quantize a complex value exactly as the AXI bus format would (pack + unpack)
template<typename AxiCfg>
inline complex_t bus_quantize(const complex_t& val) {
    return unpack_complex<AxiCfg>(pack_complex<AxiCfg>(val));
}

#endif // FFT_TYPES_H
