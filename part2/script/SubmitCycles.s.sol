// SPDX-License-Identifier: MIT
pragma solidity ^0.8.20;

import "forge-std/Script.sol";
import "../src/FlashArbExecutor.sol";

/// @notice Deployment and cycle submission script.
/// @dev Usage:
///   Deploy:    forge script script/SubmitCycles.s.sol:DeployScript --broadcast --rpc-url <RPC>
///   Validate:  forge script script/SubmitCycles.s.sol:ValidateScript --rpc-url <RPC>
contract DeployScript is Script {
    function run() external {
        vm.startBroadcast();
        FlashArbExecutor executor = new FlashArbExecutor();
        console.log("FlashArbExecutor deployed at:", address(executor));
        vm.stopBroadcast();
    }
}

contract ValidateScript is Script {
    // Replace with the deployed executor address
    address constant EXECUTOR = address(0);

    function run() external view {
        FlashArbExecutor executor = FlashArbExecutor(EXECUTOR);

        // Example: validate a 3-hop cycle.
        // In production, these would be read from the Part 1 top10.json output.
        // Tokens and pools are placeholder addresses for demonstration.
        address[] memory tokens = new address[](4);
        address[] memory pools = new address[](3);

        // Fill in from top10.json cycle data:
        // tokens[0] = starting token (also tokens[3])
        // tokens[1], tokens[2] = intermediate tokens
        // pools[0..2] = Uniswap V2 pair addresses for each hop

        uint256 amountIn = 1 ether;

        try executor.validateCycle(tokens, pools, amountIn) returns (uint256 profit) {
            console.log("Cycle is profitable! Expected profit:", profit);
        } catch {
            console.log("Cycle is NOT profitable at current reserves");
        }
    }
}
