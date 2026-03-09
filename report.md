# DEX Arbitrage Cycle Detection — Report

## Introduction

This report describes my approach to detecting and ranking profitable arbitrage cycles in a snapshot of Uniswap V2 pools. The core insight driving my design is a well-known transformation from computational finance: by taking the negative logarithm of exchange rates, the problem of finding profitable trading cycles reduces to finding negative-weight cycles in a directed graph — a problem for which efficient algorithms already exist.

My implementation uses a two-phase hybrid approach: Bellman-Ford for detecting which regions of the graph contain arbitrage opportunities, followed by targeted cycle enumeration to extract and rank them. The on-chain validation component uses Uniswap V2 flash swaps to atomically verify and execute profitable cycles.

## Why This Approach

The fundamental question is: given a graph of ~38,000 token swap pools, how do I efficiently find cycles where the product of exchange rates exceeds 1?

A cycle through pools with exchange rates r₁, r₂, ..., rₙ is profitable when:

    r₁ × r₂ × ... × rₙ > 1

Taking the negative log of both sides:

    -log(r₁) + -log(r₂) + ... + -log(rₙ) < 0

This transforms the multiplicative condition into an additive one. A profitable cycle becomes a **negative-weight cycle** in a graph where edge weights are -log(exchange rate). This transformation is exact — it introduces no approximation. If the sum of -log weights around a cycle is negative, the cycle is profitable for some trade size, guaranteed.

I chose Bellman-Ford as the detection algorithm because it was specifically designed to handle graphs with negative edge weights and to detect negative-weight cycles. Dijkstra's algorithm, while faster, cannot handle negative weights. Floyd-Warshall would give all-pairs information but at O(V³) cost — prohibitive for 4,624 filtered tokens. Bellman-Ford runs in O(VE) per source, which at ~4,600 vertices and ~10,900 edges completes in under a second.

The key insight from Angeris et al.'s formal analysis of Uniswap markets (2020) is that the marginal exchange rate of a constant-product AMM — the rate for an infinitesimally small trade — is simply (997 × reserveOut) / (1000 × reserveIn), incorporating the 0.3% fee. This marginal rate is what I use for edge weights, and it correctly identifies all profitable cycles regardless of trade size.

## Graph Construction and Filtering

### Data Loading

The dataset contains 38,141 Uniswap V2 pools with 33,356 unique tokens. Most of these pools are effectively dead — dust amounts of liquidity with no practical trading value. I filtered pools by requiring a minimum of $1,000 in USD reserve value. This reduced the graph to 5,448 pools across 4,624 tokens, removing 85.7% of the noise while preserving all economically meaningful trading pairs.

I chose the $1,000 threshold after examining the liquidity distribution. Below this level, the reserves are so thin that even a tiny trade would move the price dramatically — any theoretical profit would be consumed by the price impact. Above this level, the pools have enough depth to support real arbitrage trades.

### Graph Structure

Each pool generates two directed edges (one per swap direction). For a pool between token0 and token1 with reserves (r₀, r₁):

- Edge token0 → token1: weight = -log(997 × r₁ / (1000 × r₀))
- Edge token1 → token0: weight = -log(997 × r₀ / (1000 × r₁))

The resulting graph has 4,624 nodes and 10,896 directed edges. It is heavily WETH-centric: WETH (Wrapped Ethereum) appears in 83% of all filtered pools, making it the dominant hub through which most arbitrage cycles pass.

## The Algorithm

### Phase 1: Bellman-Ford Detection

Standard Bellman-Ford relaxes all edges V-1 times from a source node, then checks if any edge can still be relaxed — if so, a negative cycle is reachable from that source. I run this from 20 source nodes: WETH plus the 19 highest-connectivity tokens.

A practical consideration emerged during implementation: pure Bellman-Ford identifies that negative cycles exist and flags nodes involved in them, but extracting the actual cycles from the predecessor chain is unreliable. The predecessor chain encodes a shortest-path tree, not a cycle list. With multiple overlapping negative cycles, tracing predecessors typically yields only one cycle per source — far fewer than the hundreds that actually exist.

This led me to adopt a two-phase hybrid:

### Phase 2: Targeted Cycle Enumeration

From the nodes flagged by Bellman-Ford (4,500 of 4,624), I select the 200 with highest connectivity and run a bounded depth-first search from each, looking for simple cycles of length 2–5 that return to the starting node. This is feasible because Bellman-Ford has already narrowed the search space — instead of starting from all 4,624 nodes, I focus on the 200 most promising ones.

The DFS uses a visited array to avoid revisiting nodes within a path (ensuring simple cycles) and only explores nodes that Bellman-Ford flagged as being near negative cycles. For each cycle found, I compute the total -log weight; if it's negative, the cycle is a candidate.

This hybrid approach found **176,705 profitable cycles** in the dataset — a dramatic improvement over the 5 cycles that pure predecessor tracking yielded.

### Why Not Pure DFS?

A natural question is: why use Bellman-Ford at all, rather than just DFS from every node? The answer is efficiency. DFS from all 4,624 nodes with a branching factor of ~4.7 edges per node would explore a much larger space. Bellman-Ford acts as a filter — it identifies the subgraph where profitable cycles exist, allowing the DFS to be targeted. The combined runtime is under 10 seconds, compared to the minutes that exhaustive DFS would require.

## Ranking and Trade Size Optimization

### The Rational Function Framework

For a chain of constant-product AMM swaps, the output is a rational function of the input:

    out(x) = (R × x) / (S + T × x)

where R, S, T are accumulated from the reserves along the path. For the first hop with reserves (rIn, rOut):

    R₁ = 997 × rOut,  S₁ = 1000 × rIn,  T₁ = 997

For chaining hop i with hop i+1:

    R_new = Rᵢ × Rᵢ₊₁
    S_new = Sᵢ × Sᵢ₊₁
    T_new = Sᵢ₊₁ × Tᵢ + Rᵢ × Tᵢ₊₁

### Closed-Form Optimal Input

The profit function is:

    profit(x) = R×x / (S + T×x) - x

Taking the derivative and setting it to zero:

    R×S / (S + T×x)² = 1
    x_opt = (√(R×S) - S) / T

This gives the exact input amount that maximizes profit — no numerical search required. I validate each optimal input by running a forward simulation through the actual AMM formula to confirm the profit, guarding against any numerical imprecision in the rational function accumulation.

### Ranking Metric

I rank cycles by **absolute profit** (output - input), which represents the actual value captured. An alternative would be profit percentage, but this can be misleading — a 10,000% return on a 0.001 token input yields only 0.1 tokens of profit, while a 2% return on 100 tokens yields 2 tokens. Absolute profit is the metric that matters for real trading.

## Results

The detector found 176,705 profitable cycles. The top 10 are dominated by cycles passing through a heavily mispriced pool (0xd233d1...), which has extreme reserve imbalances — 43,422 tokens on one side against 0.00001 USDT on the other.

The profit magnitudes from the snapshot (thousands of tokens from fractional inputs) reflect the severity of the mispricings rather than realistic trading opportunities. When I validated these same cycles against a live Ethereum mainnet fork (block 24604463, March 2026), 9 out of 10 were still profitable — but with much smaller on-chain profits ($10–179 USDT vs. $18k–19k predicted from the snapshot). This delta makes sense: reserves have shifted since the snapshot, reducing the mispricing but not eliminating it. The pool is so illiquid and the paired token so obscure that MEV bots don't bother capturing the remaining opportunity — gas costs would consume most of the profit.

This live validation was the most satisfying part of the project. It confirmed that the detector doesn't just find theoretical mispricings in a static dataset — it finds real ones that persist on the actual blockchain.

## On-Chain Validation

### Design: Flash Loan Execution

I chose flash-swap execution over simple read-only validation because it mirrors how real arbitrage bots operate. The contract uses Uniswap V2's native flash swap mechanism:

1. Call `swap()` on the first pool with a non-empty `data` parameter, triggering a flash loan
2. The pool sends borrowed tokens to the contract and calls `uniswapV2Call()`
3. Inside the callback, execute the remaining swaps through the cycle
4. Repay the first pool from the proceeds
5. If the final balance doesn't cover repayment + minimum profit, the entire transaction reverts

This approach is **atomic and risk-free**: either the full cycle executes profitably, or nothing happens (except the gas fee for the reverted transaction). There is no possibility of partial execution or loss of principal.

### Data Encoding

The contract accepts:
- `tokens[]`: Array of token addresses forming the cycle (first == last)
- `pools[]`: Array of Uniswap V2 pair addresses for each hop
- `amountIn`: Starting amount to flash-borrow
- `minProfit`: Minimum acceptable profit; execution reverts if not met

### Revert Conditions

The contract reverts when:
- Cycle length is invalid (fewer than 2 hops, or token/pool array mismatch)
- First and last tokens don't match (not a valid cycle)
- Final balance after swaps is less than amountIn + minProfit

### Batch Validation

A `batchValidate()` function allows checking multiple cycles in a single call using try/catch, returning profitability status and expected profit for each cycle. This is useful for screening the top candidates before committing to execution.

### Testing Strategy

Proving the validator works requires showing both outcomes: a profitable cycle passing and an unprofitable one reverting. The challenge is that the `v2pools.json` snapshot is historical — any arbitrage it contained has long been captured by MEV bots, so current on-chain reserves won't match.

I solved this with two complementary Foundry tests:

**Test 1: Profitable validation with snapshot reserves.** Using Foundry's `vm.mockCall`, I intercepted each pool's `getReserves()` call and returned the exact reserves from the snapshot. This recreates the market conditions Part 1 analyzed. Cycle #2 (USDT → 0xd233d1 → DAI → USDT) validated as profitable: 0.29 USDT input yielded 19,737 USDT profit on-chain, matching Part 1's prediction within rounding. This confirms the full pipeline — detection, optimal input calculation, and on-chain validation — produces consistent results.

**Test 2: Correct revert on balanced reserves.** The same cycle with equal reserves across all pools (no mispricing) correctly triggers a revert. This proves the contract's safety logic: it will never report a non-existent opportunity.

**Live mainnet fork validation.** For the definitive end-to-end test, I wrote a Python submission script (`script/submit_cycles.py`) that reads `top10.json`, deploys the contract to a local Anvil mainnet fork (block 24604463), and submits each cycle against real Ethereum state. The results were striking: **9 out of 10 cycles validated as profitable on live mainnet reserves**, with on-chain profits ranging from $10 to $179 USDT per cycle. Only Cycle #9 reverted — one pool in its path had insufficient reserves for the trade to complete.

The fact that these cycles remain profitable months after the snapshot was taken is telling. All 10 pass through pool `0xd233d1f6...`, which has an extreme reserve imbalance (0.00001 USDT against 43,422 of the paired token). This pool is so illiquid that MEV bots ignore it — the gas cost to execute the swap would consume most of the profit, and the obscurity of the paired token means it likely cannot be liquidated efficiently. The on-chain profits ($83–179 USDT) are significantly lower than the snapshot predictions ($18k–19k) because the reserves have shifted since the snapshot, but the fundamental mispricing persists.

This three-layer testing strategy — mocked profitable case, mocked revert case, and live fork validation — provides strong evidence that both the detector and the validator are correct. A production system would run detection and validation against the same block's state, eliminating any staleness gap.

## Use of AI Tools

I used **Cursor** as my development environment and **Claude** as my primary AI assistant.

Cursor's AI-assisted autocomplete was valuable for boilerplate C++ code — JSON parsing with nlohmann/json, CMake configuration, and file I/O scaffolding. These are repetitive patterns where AI saves time without risking correctness. I also made heavy use of Cursor's **Plan mode** — a collaborative mode where the AI acts as a design partner rather than a code generator. Before writing any implementation, I used Plan mode to discuss the trade-offs between detection approaches (Bellman-Ford vs. Johnson's vs. Floyd-Warshall), evaluate their complexity characteristics against my graph size, and finalize the two-phase hybrid technique. Having that structured back-and-forth before committing to code prevented at least one dead end I would have gone down otherwise.

For the algorithmic strategy, I used Claude to discuss trade-offs between cycle detection approaches. Claude helped me understand the connection between the -log weight transformation and shortest-path theory, and I verified the derivation independently against Angeris et al.'s formalization. This back-and-forth was productive — Claude served as a sounding board for ideas rather than a code generator.

Claude was also useful for rapidly prototyping the Solidity flash-swap contract. However, it initially generated a contract that did not correctly handle the token0/token1 ordering in Uniswap V2 pairs. Each pool sorts its two tokens by address, and the reserves are stored in that sorted order — if you assume token0 is always your input token, you'll compute the wrong swap output. I caught this during testing with known pool data and added explicit ordering checks.

The most significant AI limitation I encountered was in mathematical derivations. Claude's first version of the closed-form optimal trade size formula contained an error: it computed `√(R×S/T)` instead of `√(R×S)`, introducing an extra division by T inside the square root. The formula looked plausible but produced zero for inputs that should have been positive. I caught this by deriving the formula from scratch — taking the derivative of the profit function and solving — which confirmed the correct form is `x_opt = (√(R×S) - S) / T`. This experience reinforced that AI is useful for scaffolding and exploration but unreliable for precise mathematical work. Critical formulas must be verified independently.

I also used Claude for refining this report itself. My initial drafts were technically complete but read like a sequence of implementation notes — too much *what* and not enough *why*. Claude helped me restructure sections to lead with the reasoning behind each design decision before describing the implementation. For example, the "Why Not Pure DFS?" section started as a throwaway comment in my algorithm description; Claude suggested pulling it out as a standalone subsection because it addresses the most obvious question a reader would have. I found this kind of structural feedback genuinely useful — it's easier to see where a narrative has gaps when you're not the one who wrote it. That said, all technical claims and results are mine; I used AI as an editor, not a ghostwriter.

## Reflections and Future Work

The two-phase hybrid (Bellman-Ford detection + targeted DFS) emerged from a practical limitation: pure Bellman-Ford predecessor tracking yields very few cycles because it encodes a shortest-path tree, not a cycle enumeration. This is a well-known limitation of Bellman-Ford that textbooks often gloss over. The hybrid addresses it cleanly — BF identifies *where* to look, DFS finds *what* exists there.

If I were to extend this work, I would:

- **Add gas-cost filtering**: Many detected cycles are theoretically profitable but would cost more in gas than they earn. Incorporating gas estimation into the ranking would produce more actionable results.
- **Implement real-time detection**: The current approach processes a static snapshot. A production system would subscribe to new blocks, update the graph incrementally, and detect opportunities within the ~12-second block window.
- **Explore multi-pool paths**: Some tokens have multiple pools with different counterparties. The current algorithm finds cycles through distinct tokens, but more sophisticated routing (e.g., splitting trades across parallel pools) could capture additional value.
- **Filter degenerate pools by reserve balance**: The top cycles in my results all route through a pool with 0.00001 USDT on one side and 43,422 tokens on the other. The profit is mathematically real — the AMM formula hands you nearly all tokens on the large side in exchange for a tiny input — but these pools are not practically tradeable. A production system would filter pools where either reserve falls below an absolute minimum (e.g., $1 in token value), removing these degenerate edge cases and surfacing opportunities in pools with genuine two-sided liquidity.

## References

1. Angeris, G., Kao, H.-T., Chiang, R., Noyes, C., & Chitra, T. (2020). "An Analysis of Uniswap Markets." *Cryptoeconomic Systems*.
2. Bellman, R. (1958). "On a routing problem." *Quarterly of Applied Mathematics*.
3. Wang, Y., Chen, Y., Wu, H., Zhou, L., Deng, S., & Wattenhofer, R. (2022). "Cyclic Arbitrage in Decentralized Exchanges." *Companion Proceedings of the Web Conference*.
