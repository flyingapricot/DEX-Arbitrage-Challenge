#pragma once

#include <cmath>
#include <vector>

namespace amm {

// Uniswap V2 swap output with 0.3% fee (fee factor = 997/1000).
// Given reserves (reserve_in, reserve_out) and an input amount,
// returns the output amount after fees.
inline double compute_output(double reserve_in, double reserve_out, double amount_in) {
    if (reserve_in <= 0 || reserve_out <= 0 || amount_in <= 0) return 0.0;
    double amount_in_with_fee = amount_in * 997.0;
    double numerator = amount_in_with_fee * reserve_out;
    double denominator = reserve_in * 1000.0 + amount_in_with_fee;
    return numerator / denominator;
}

// Marginal exchange rate for an infinitesimal trade (used for -log edge weights).
// This is the "best case" rate before price impact.
inline double marginal_rate(double reserve_in, double reserve_out) {
    if (reserve_in <= 0 || reserve_out <= 0) return 0.0;
    return (997.0 * reserve_out) / (1000.0 * reserve_in);
}

// Simulate a full cycle of swaps, returning the final output amount.
// Each hop is defined by (reserve_in, reserve_out) for the relevant pool direction.
struct HopParams {
    double reserve_in;
    double reserve_out;
};

inline double simulate_cycle(const std::vector<HopParams>& hops, double amount_in) {
    double current = amount_in;
    for (const auto& hop : hops) {
        current = compute_output(hop.reserve_in, hop.reserve_out, current);
        if (current <= 0) return 0.0;
    }
    return current;
}

// For a chain of constant-product AMM swaps, the output is a rational function:
//   out(x) = (R * x) / (S + T * x)
// where R, S, T are accumulated from reserves along the path.
//
// The profit-maximizing input is:
//   x_opt = (sqrt(R * S / T) - S) / T   (when R/T > 1, i.e. cycle is profitable)
struct RationalParams {
    double R = 0.0;
    double S = 0.0;
    double T = 0.0;
};

// Build the rational function parameters for a cycle.
// For a single hop: out(x) = (997 * rOut * x) / (1000 * rIn + 997 * x)
//   => R = 997 * rOut, S = 1000 * rIn, T = 997
// For chaining two functions f(x) = R1*x/(S1+T1*x) and g(y) = R2*y/(S2+T2*y):
//   g(f(x)) = (R1*R2*x) / (S1*S2 + (S2*T1 + R1*T2)*x)
//   => R_new = R1*R2, S_new = S1*S2, T_new = S2*T1 + R1*T2
inline RationalParams build_rational(const std::vector<HopParams>& hops) {
    if (hops.empty()) return {};

    // Start with the first hop
    RationalParams p;
    p.R = 997.0 * hops[0].reserve_out;
    p.S = 1000.0 * hops[0].reserve_in;
    p.T = 997.0;

    for (size_t i = 1; i < hops.size(); ++i) {
        double R2 = 997.0 * hops[i].reserve_out;
        double S2 = 1000.0 * hops[i].reserve_in;
        double T2 = 997.0;

        double new_R = p.R * R2;
        double new_S = p.S * S2;
        double new_T = S2 * p.T + p.R * T2;

        p.R = new_R;
        p.S = new_S;
        p.T = new_T;
    }
    return p;
}

// Compute optimal input amount for a cycle using closed-form solution.
// Derivation: profit(x) = R*x/(S+T*x) - x, set d(profit)/dx = 0:
//   R*S/(S+T*x)^2 = 1  -->  x_opt = (sqrt(R*S) - S) / T
// Returns 0 if the cycle is not profitable.
inline double optimal_input(const RationalParams& p) {
    if (p.T <= 0 || p.S <= 0 || p.R <= 0) return 0.0;

    double sqrt_RS = std::sqrt(p.R * p.S);
    if (sqrt_RS <= p.S) return 0.0;  // not profitable

    double x_opt = (sqrt_RS - p.S) / p.T;
    return (x_opt > 0) ? x_opt : 0.0;
}

// Evaluate the rational function: out(x) = R*x / (S + T*x)
inline double evaluate_rational(const RationalParams& p, double x) {
    if (x <= 0 || p.S + p.T * x <= 0) return 0.0;
    return (p.R * x) / (p.S + p.T * x);
}

} // namespace amm
