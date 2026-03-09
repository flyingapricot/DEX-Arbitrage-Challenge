# DEX Arbitrage Detector — Neeraj

Detects and ranks profitable arbitrage cycles in Uniswap V2 pools using Bellman-Ford negative cycle detection, with on-chain validation via a flash-swap Solidity contract.

## Part 1: Off-Chain Cycle Detection (C++)

### Prerequisites
- C++17 compiler (GCC 11+ or Clang 14+)
- CMake 3.16+

### Build & Run

```bash
cd part1
mkdir -p build && cd build
cmake ..
cmake --build .

# Run with default settings (min $1000 USD liquidity filter)
./arbitrage_detector ../../v2pools.json

# Custom liquidity threshold
./arbitrage_detector ../../v2pools.json 5000
```

### Output
- **stdout**: Human-readable Top-10 table with cycle paths, profits, and optimal trade sizes
- **output/top10.json**: Machine-readable results for downstream consumption
- **top10.json** is under **part1/build/output**.

## Part 2: On-Chain Validation (Solidity / Foundry)

### Prerequisites
- [Foundry](https://book.getfoundry.sh/getting-started/installation)

### Build & Test

```bash
cd part2
forge build
forge test -vv
```

### Unit Tests

The test suite covers both profitable and non-profitable cases:

```bash
forge test -vv
```

- `test_validateCycle_profitable_with_snapshot_reserves` — mocks pool reserves from the snapshot, validates Cycle #2 as profitable (19,737 USDT profit from 0.29 USDT input)
- `test_validateCycle_reverts_when_not_profitable` — balanced reserves, correctly reverts

### Deployment & Submission (Mainnet Fork)

Validate cycles against real Ethereum state using a local Anvil fork:

```bash
# 1. Get a free Alchemy API key from https://www.alchemy.com/
#    Then set it:
export ETH_RPC_URL=https://eth-mainnet.g.alchemy.com/v2/YOUR_KEY

# 2. Start a local mainnet fork (keep this running in a separate terminal):
anvil --fork-url $ETH_RPC_URL

# 3. Deploy the contract (uses Anvil's pre-funded test account):
forge script script/SubmitCycles.s.sol:DeployScript \
  --broadcast --rpc-url http://localhost:8545 \
  --private-key 0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80

# 4. Copy the deployed address from the output, then submit all cycles:
python3 script/submit_cycles.py 0xDEPLOYED_ADDRESS --rpc http://localhost:8545
```

The submission script reads `top10.json` from Part 1, queries each token's decimals,
and calls `validateCycle()` for each cycle. Cycles that are still profitable report
the on-chain profit; stale cycles (already captured by MEV bots) correctly revert.

### Contract

**FlashArbExecutor.sol** — Validates and executes arbitrage using Uniswap V2 flash swaps:
- `validateCycle()` — Read-only profitability check using live reserves
- `executeCycle()` — Atomic flash-loan execution (borrow → swap cycle → repay → profit)
- `batchValidate()` — Check multiple cycles in one call

## Project Structure

```
neeraj/
├── part1/
│   ├── CMakeLists.txt
│   ├── include/
│   │   ├── amm.hpp          # Uniswap V2 swap math + optimal trade size
│   │   ├── bellman_ford.hpp  # BF detection + cycle enumeration
│   │   ├── graph.hpp         # Pool loading, graph construction
│   │   └── json.hpp          # nlohmann/json (header-only)
│   └── src/
│       └── main.cpp          # Entry point, ranking, output
├── part2/
│   ├── src/
│   │   ├── FlashArbExecutor.sol
│   │   └── interfaces/IUniswapV2.sol
│   ├── test/FlashArbExecutor.t.sol
│   └── script/
│       ├── SubmitCycles.s.sol
│       └── submit_cycles.py
├── report.md
└── README.md
```
