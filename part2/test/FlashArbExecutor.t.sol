// SPDX-License-Identifier: MIT
pragma solidity ^0.8.20;

import "forge-std/Test.sol";
import "../src/FlashArbExecutor.sol";
import "../src/interfaces/IUniswapV2.sol";

contract FlashArbExecutorTest is Test {
    FlashArbExecutor executor;

    function setUp() public {
        executor = new FlashArbExecutor();
    }

    // =========================================================================
    // Unit tests for AMM math
    // =========================================================================

    function test_getAmountOut() public view {
        // Pool: 100 ETH / 200,000 USDC. Swap 1 ETH in.
        uint256 out = executor.getAmountOut(1 ether, 100 ether, 200_000 ether);
        assertGt(out, 1974 ether);
        assertLt(out, 1976 ether);
    }

    function test_getAmountOut_small() public view {
        uint256 out = executor.getAmountOut(0.001 ether, 100 ether, 200_000 ether);
        assertGt(out, 1.993 ether);
        assertLt(out, 1.995 ether);
    }

    function test_getAmountOut_zero() public view {
        assertEq(executor.getAmountOut(0, 100 ether, 200_000 ether), 0);
    }

    function test_owner() public view {
        assertEq(executor.owner(), address(this));
    }

    function test_invalidCycleLength() public {
        address[] memory tokens = new address[](2);
        address[] memory pools = new address[](1);
        tokens[0] = address(1);
        tokens[1] = address(1);
        pools[0] = address(2);

        vm.expectRevert(FlashArbExecutor.InvalidCycleLength.selector);
        executor.validateCycle(tokens, pools, 1 ether);
    }

    // =========================================================================
    // Integration test: validate a cycle with mocked pool reserves from snapshot
    // This proves the full Part 1 -> Part 2 pipeline works.
    // =========================================================================

    // Cycle #2 from top10.json: USDT -> 0xd233d1 -> DAI -> USDT (3 hops)
    address constant USDT   = 0xdAC17F958D2ee523a2206206994597C13D831ec7;
    address constant TOKEN1 = 0xd233D1f6FD11640081aBB8db125f722b5dc729dc;
    address constant DAI    = 0x6B175474E89094C44Da98b954EedeAC495271d0F;

    address constant POOL0  = 0x50b6071561f068963Bcfe2B341126cd6aCcaFAFb;
    address constant POOL1  = 0x1d1126cc2C77384448913b41fbf308563AaE1f16;
    address constant POOL2  = 0xB20bd5D04BE54f870D5C0d3cA85d82b34B836405;

    function _mockPool(
        address pool,
        address token0,
        address token1,
        uint112 reserve0,
        uint112 reserve1
    ) internal {
        vm.mockCall(pool, abi.encodeCall(IUniswapV2Pair.token0, ()), abi.encode(token0));
        vm.mockCall(pool, abi.encodeCall(IUniswapV2Pair.token1, ()), abi.encode(token1));
        vm.mockCall(
            pool,
            abi.encodeCall(IUniswapV2Pair.getReserves, ()),
            abi.encode(reserve0, reserve1, uint32(block.timestamp))
        );
    }

    function test_validateCycle_profitable_with_snapshot_reserves() public {
        // Mock pool reserves to match the v2pools.json snapshot.
        // This simulates calling getReserves() and getting the snapshot data back,
        // proving the cycle Part 1 detected is indeed profitable.

        // Pool 0: token0=0xd233d1 (9 dec), token1=USDT (6 dec)
        //   reserve0 = 43422.110451954 * 10^9 = 43422110451954
        //   reserve1 = 0.00001 * 10^6 = 10
        _mockPool(POOL0, TOKEN1, USDT, 43422110451954, 10);

        // Pool 1: token0=DAI (18 dec), token1=0xd233d1 (9 dec)
        //   reserve0 = 34842.82... * 10^18 ≈ 34842821405583194634723
        //   reserve1 = 32690.98... * 10^9 = 32690980706976
        _mockPool(POOL1, DAI, TOKEN1, uint112(34842821405583194634723), 32690980706976);

        // Pool 2: token0=DAI (18 dec), token1=USDT (6 dec)
        //   reserve0 = 7322359.74... * 10^18 (truncated for uint112)
        //   reserve1 = 7321999.82... * 10^6 = 7321999821458
        _mockPool(POOL2, DAI, USDT, uint112(7322359744730323944491835), 7321999821458);

        // Build cycle arrays
        address[] memory tokens = new address[](4);
        tokens[0] = USDT;
        tokens[1] = TOKEN1;
        tokens[2] = DAI;
        tokens[3] = USDT;

        address[] memory pools = new address[](3);
        pools[0] = POOL0;
        pools[1] = POOL1;
        pools[2] = POOL2;

        // amountIn = 0.2914532 USDT = 291453 raw (6 decimals)
        uint256 amountIn = 291453;

        uint256 profit = executor.validateCycle(tokens, pools, amountIn);
        assertGt(profit, 0, "Cycle should be profitable with snapshot reserves");

        emit log_named_uint("Input (raw USDT)", amountIn);
        emit log_named_uint("Profit (raw USDT)", profit);
        emit log_named_uint("Profit % (x100)", profit * 10000 / amountIn);
    }

    function test_validateCycle_reverts_when_not_profitable() public {
        // Same cycle but with balanced reserves — no arbitrage opportunity.
        // This proves the revert logic works correctly.
        _mockPool(POOL0, TOKEN1, USDT, 1000000, 1000000);
        _mockPool(POOL1, DAI, TOKEN1, 1000000, 1000000);
        _mockPool(POOL2, DAI, USDT, 1000000, 1000000);

        address[] memory tokens = new address[](4);
        tokens[0] = USDT;
        tokens[1] = TOKEN1;
        tokens[2] = DAI;
        tokens[3] = USDT;

        address[] memory pools = new address[](3);
        pools[0] = POOL0;
        pools[1] = POOL1;
        pools[2] = POOL2;

        vm.expectRevert();
        executor.validateCycle(tokens, pools, 1000);
    }
}
