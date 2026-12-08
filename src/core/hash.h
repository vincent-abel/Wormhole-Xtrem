// Deterministic hashing and a small counter-based random generator.
// Everything procedural in the game derives from these, so the same seed always gives the same universe.
#pragma once
#include <cstdint>

namespace wx {

inline uint64_t mix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}
inline uint64_t hashCombine(uint64_t a, uint64_t b) { return mix64(a ^ (mix64(b) + 0x9E3779B97F4A7C15ull + (a << 6) + (a >> 2))); }
template <typename... Rest>
inline uint64_t hashCombine(uint64_t a, uint64_t b, Rest... rest) { return hashCombine(hashCombine(a, b), uint64_t(rest)...); }

class Rng {
public:
    explicit Rng(uint64_t seed) : state_(mix64(seed)) {}
    uint64_t next() {
        state_ += 0x9E3779B97F4A7C15ull;
        uint64_t z = state_;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    uint32_t next32() { return uint32_t(next() >> 32); }
    double uniform() { return double(next() >> 11) * (1.0 / 9007199254740992.0); }   // [0, 1)
    double range(double a, double b) { return a + (b - a) * uniform(); }
    int rangeInt(int a, int b) { return a + int(uniform() * double(b - a + 1)); }       // inclusive

private:
    uint64_t state_;
};

}  // namespace wx
