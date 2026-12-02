#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace Arcade {
using Tick = std::uint32_t;
struct Vec { float x, y, z; };
constexpr Tick burstDuration = 1100;
constexpr std::size_t burstLimit = 12, piecesPerBurst = 18;

struct Burst {
    bool active{};
    Tick start{}, seed{};
    Vec origin{};
};

struct Effects {
    std::array<Burst, burstLimit> bursts{};
    unsigned nextBurst{};
    void fallen(Vec feet, Tick now) {
        bursts[nextBurst] = {true, now, now ^ (nextBurst * 2654435761u), {feet.x, feet.y + 1, feet.z}};
        nextBurst = (nextBurst + 1) % burstLimit;
    }
};

inline float randomUnit(Tick& state) {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(state >> 8) / 16777216.0f;
}

template<class Emit>
void particles(const Burst& burst, Tick now, Emit emit) {
    const Tick age = now - burst.start;
    if (!burst.active || age >= burstDuration) return;
    const float t = static_cast<float>(age) * .001f;
    const auto alpha = static_cast<Tick>(240.0f * (std::min)(1.0f, (burstDuration-age)/420.0f));
    constexpr Tick colors[] = {0xffcf54, 0x66e8d7, 0xff70a3, 0xb398ff, 0x8dd3ff, 0xff8858};
    Tick rng = burst.seed;
    for (unsigned i = 0; i < piecesPerBurst; ++i) {
        const float vx = randomUnit(rng)*3.2f - 1.6f;
        const float vy = .7f + randomUnit(rng)*2.1f;
        const float vz = randomUnit(rng)*3.2f - 1.6f;
        const float rotation = randomUnit(rng)*6.28f + t*(2.5f + i%5);
        const Vec p{burst.origin.x + (.04f+t)*vx, burst.origin.y + t*(vy - 2.45f*t),
                    burst.origin.z + (.04f+t)*vz};
        emit(p, rotation, (alpha << 24) | colors[i % std::size(colors)]);
    }
}
}
