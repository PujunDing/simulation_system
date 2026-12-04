#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <random>
#include <vector>

namespace vo {

// The recorded high-load sessions used mt19937_64 with paired ascending
// Fisher-Yates swaps. std::shuffle does not specify how many engine draws to use.
inline uint32_t uniformBelow(std::mt19937_64& generator, uint32_t bound) {
    // Unbiased multiply-and-reject reduction of a 64-bit draw to [0,bound).
    // Split the 64x32 product into halves to support C++17 without __int128.
    const uint64_t threshold = (uint64_t{0} - bound) % bound;
    while (true) {
        const uint64_t value = generator();
        const uint64_t lowPart = uint64_t(static_cast<uint32_t>(value)) * bound;
        const uint64_t highPart = (value >> 32) * bound + (lowPart >> 32);
        const uint64_t lowBits = (highPart << 32) | static_cast<uint32_t>(lowPart);
        if (lowBits >= threshold) return static_cast<uint32_t>(highPart >> 32);
    }
}

// count is constrained by the single 32+5*count-byte frame description/PPP MTU.
inline std::vector<int> sourceGroupOrder(uint32_t count, uint64_t seed) {
    std::vector<int> groups(count);
    std::iota(groups.begin(), groups.end(), 0);
    if (count < 2) return groups;
    std::mt19937_64 generator(seed);
    uint32_t i = 1;
    if (count % 2 == 0) {
        std::swap(groups[i], groups[uniformBelow(generator, 2)]);
        ++i;
    }
    while (i < count) {
        const uint32_t firstBound = i+1;
        const uint32_t secondBound = i+2;
        const uint32_t pair = uniformBelow(generator, firstBound*secondBound);
        std::swap(groups[i], groups[pair/secondBound]);
        std::swap(groups[i+1], groups[pair%secondBound]);
        i += 2;
    }
    return groups;
}

// The old runner instantiated normal_distribution for each tick, using the
// second polar coordinate and discarding its companion. libc++ selects the
// other coordinate. Keep the original draw sequence for archived media seeds.
inline double reportJitterMs(std::mt19937_64& generator) {
    auto unit = [&] {
        return std::min(std::ldexp(static_cast<double>(generator()),-64),
                        std::nextafter(1.,0.));
    };
    double x,y,radius2;
    do {
        x = 2.*unit()-1.;
        y = 2.*unit()-1.;
        radius2 = x*x+y*y;
    } while (radius2 >= 1. || radius2 == 0.);
    const double normal = y*std::sqrt(-2.*std::log(radius2)/radius2);
    return std::clamp(5.*normal,-15.,15.);
}
}
