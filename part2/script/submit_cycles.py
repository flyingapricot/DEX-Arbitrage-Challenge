#!/usr/bin/env python3
"""
Submit cycles from Part 1's top10.json to the on-chain validator.

Usage:
  1. Start a mainnet fork:
     anvil --fork-url $ETH_RPC_URL

  2. Deploy the contract:
     forge script script/SubmitCycles.s.sol:DeployScript \
       --broadcast --rpc-url http://localhost:8545 \
       --private-key 0xac0974bec39a17e36ba4a6b4d238ff944bacb478cbed5efcae784d7bf4f2ff80

  3. Run this script with the deployed address:
     python3 script/submit_cycles.py <DEPLOYED_ADDRESS> [--rpc http://localhost:8545]
"""

import json
import subprocess
import sys
import os

def run_cast(args, rpc_url):
    """Run a cast command and return stdout."""
    cmd = ["cast"] + args + ["--rpc-url", rpc_url]
    result = subprocess.run(cmd, capture_output=True, text=True)
    return result.stdout.strip(), result.returncode, result.stderr.strip()

def format_address_array(addrs):
    """Format addresses as Solidity array literal for cast."""
    return "[" + ",".join(addrs) + "]"

def get_token_decimals(token, rpc_url):
    """Query token decimals from the chain."""
    out, code, _ = run_cast(["call", token, "decimals()(uint8)"], rpc_url)
    if code == 0 and out:
        try:
            return int(out)
        except ValueError:
            pass
    return 18  # default

def main():
    if len(sys.argv) < 2:
        print("Usage: python3 submit_cycles.py <CONTRACT_ADDRESS> [--rpc URL]")
        sys.exit(1)

    contract = sys.argv[1]
    rpc_url = "http://localhost:8545"
    for i, arg in enumerate(sys.argv):
        if arg == "--rpc" and i + 1 < len(sys.argv):
            rpc_url = sys.argv[i + 1]

    # Find top10.json
    script_dir = os.path.dirname(os.path.abspath(__file__))
    top10_path = os.path.join(script_dir, "..", "..", "part1", "build", "output", "top10.json")
    if not os.path.exists(top10_path):
        top10_path = os.path.join(script_dir, "..", "..", "part1", "output", "top10.json")
    if not os.path.exists(top10_path):
        print(f"Error: Cannot find top10.json. Looked in:\n  {top10_path}")
        sys.exit(1)

    with open(top10_path) as f:
        cycles = json.load(f)

    print(f"Loaded {len(cycles)} cycles from {top10_path}")
    print(f"Contract: {contract}")
    print(f"RPC:      {rpc_url}")
    print("=" * 80)

    for i, cycle in enumerate(cycles):
        tokens = cycle["cycle"]
        pools = cycle["pools"]
        num_hops = len(pools)

        # Determine decimals of the starting token to convert optimal_input
        decimals = get_token_decimals(tokens[0], rpc_url)
        amount_raw = int(cycle["optimal_input"] * (10 ** decimals))
        if amount_raw <= 0:
            amount_raw = 1

        tokens_arg = format_address_array(tokens)
        pools_arg = format_address_array(pools)

        print(f"\nCycle #{i+1} ({num_hops} hops)")
        print(f"  Path: {' -> '.join([t[:10]+'...' for t in tokens])}")
        print(f"  Input: {cycle['optimal_input']:.6f} ({amount_raw} raw, {decimals} decimals)")
        print(f"  Expected profit: {cycle['expected_profit']:.6f} ({cycle['profit_pct']:.2f}%)")

        # Call validateCycle on the contract
        sig = "validateCycle(address[],address[],uint256)(uint256)"
        out, code, err = run_cast(
            ["call", contract, sig, tokens_arg, pools_arg, str(amount_raw)],
            rpc_url
        )

        if code == 0 and out:
            # cast may return "83657427 [8.365e7]" — take only the first token
            profit_raw = int(out.split()[0])
            profit_human = profit_raw / (10 ** decimals)
            print(f"  RESULT: PROFITABLE - on-chain profit = {profit_human:.6f} ({profit_raw} raw)")
        else:
            # Extract revert reason if available
            if "CycleNotProfitable" in err:
                print(f"  RESULT: NOT PROFITABLE (reserves have changed since snapshot)")
            elif "revert" in err.lower():
                print(f"  RESULT: REVERTED - {err[:200]}")
            else:
                print(f"  RESULT: CALL FAILED - {err[:200]}")

    print("\n" + "=" * 80)
    print("Done. Cycles that show 'NOT PROFITABLE' have been arbitraged since the snapshot.")
    print("This is expected behavior — the validator correctly detects stale opportunities.")

if __name__ == "__main__":
    main()
