// SPDX-License-Identifier: MIT
pragma solidity ^0.8.20;

import "./interfaces/IUniswapV2.sol";

/// @title FlashArbExecutor
/// @notice Validates and executes arbitrage cycles using Uniswap V2 flash swaps.
/// @dev Uses the first pool's flash swap to borrow tokens, swaps through the cycle,
///      and repays the loan. If the cycle isn't profitable, the entire tx reverts.
contract FlashArbExecutor {
    address public immutable owner;

    error NotOwner();
    error CycleNotProfitable(uint256 finalAmount, uint256 requiredAmount);
    error InvalidCycleLength();
    error TokenMismatch(uint256 hopIndex);
    error InsufficientOutput(uint256 hopIndex, uint256 expected, uint256 actual);

    constructor() {
        owner = msg.sender;
    }

    modifier onlyOwner() {
        if (msg.sender != owner) revert NotOwner();
        _;
    }

    /// @notice Compute the Uniswap V2 swap output for a given input.
    /// @dev amountOut = (amountIn * 997 * reserveOut) / (reserveIn * 1000 + amountIn * 997)
    function getAmountOut(
        uint256 amountIn,
        uint256 reserveIn,
        uint256 reserveOut
    ) public pure returns (uint256) {
        uint256 amountInWithFee = amountIn * 997;
        uint256 numerator = amountInWithFee * reserveOut;
        uint256 denominator = reserveIn * 1000 + amountInWithFee;
        return numerator / denominator;
    }

    /// @notice Validate a cycle without executing it. Returns expected profit.
    /// @param tokens Array of token addresses in the cycle (first == last)
    /// @param pools Array of pool addresses for each hop
    /// @param amountIn Starting amount of the first token
    /// @return profit Expected profit (output - input), reverts if not profitable
    function validateCycle(
        address[] calldata tokens,
        address[] calldata pools,
        uint256 amountIn
    ) external view returns (uint256 profit) {
        uint256 numHops = pools.length;
        if (numHops < 2 || tokens.length != numHops + 1) revert InvalidCycleLength();
        if (tokens[0] != tokens[numHops]) revert TokenMismatch(numHops);

        uint256 currentAmount = amountIn;

        for (uint256 i = 0; i < numHops; i++) {
            IUniswapV2Pair pair = IUniswapV2Pair(pools[i]);
            (uint112 reserve0, uint112 reserve1,) = pair.getReserves();

            address token0 = pair.token0();
            (uint256 reserveIn, uint256 reserveOut) = tokens[i] == token0
                ? (uint256(reserve0), uint256(reserve1))
                : (uint256(reserve1), uint256(reserve0));

            currentAmount = getAmountOut(currentAmount, reserveIn, reserveOut);
        }

        if (currentAmount <= amountIn) {
            revert CycleNotProfitable(currentAmount, amountIn);
        }

        return currentAmount - amountIn;
    }

    /// @notice Execute an arbitrage cycle using a flash swap from the first pool.
    /// @param tokens Token addresses in the cycle (first == last)
    /// @param pools Pool addresses for each hop
    /// @param amountIn Amount to flash-borrow and trade
    /// @param minProfit Minimum acceptable profit; reverts if less
    function executeCycle(
        address[] calldata tokens,
        address[] calldata pools,
        uint256 amountIn,
        uint256 minProfit
    ) external onlyOwner {
        uint256 numHops = pools.length;
        if (numHops < 2 || tokens.length != numHops + 1) revert InvalidCycleLength();
        if (tokens[0] != tokens[numHops]) revert TokenMismatch(numHops);

        // Encode cycle data for the flash swap callback
        bytes memory data = abi.encode(tokens, pools, amountIn, minProfit);

        // Initiate flash swap from the first pool
        IUniswapV2Pair firstPair = IUniswapV2Pair(pools[0]);
        address token0 = firstPair.token0();

        // Determine which token we're borrowing and how much output to request
        (uint112 reserve0, uint112 reserve1,) = firstPair.getReserves();
        (uint256 reserveIn, uint256 reserveOut) = tokens[0] == token0
            ? (uint256(reserve0), uint256(reserve1))
            : (uint256(reserve1), uint256(reserve0));

        uint256 amountOut = getAmountOut(amountIn, reserveIn, reserveOut);

        // Flash swap: request tokens[1] output, provide callback data
        (uint256 amount0Out, uint256 amount1Out) = tokens[0] == token0
            ? (uint256(0), amountOut)
            : (amountOut, uint256(0));

        firstPair.swap(amount0Out, amount1Out, address(this), data);
    }

    /// @notice Uniswap V2 flash swap callback. Executes remaining hops and repays.
    /// @dev Called by the first pool after sending us the borrowed tokens.
    function uniswapV2Call(
        address,
        uint256,
        uint256,
        bytes calldata data
    ) external {
        (
            address[] memory tokens,
            address[] memory pools,
            uint256 amountIn,
            uint256 minProfit
        ) = abi.decode(data, (address[], address[], uint256, uint256));

        // The first pool already sent us tokens[1]. Now execute hops 1..n-1.
        uint256 currentAmount = IERC20(tokens[1]).balanceOf(address(this));

        for (uint256 i = 1; i < pools.length; i++) {
            IUniswapV2Pair pair = IUniswapV2Pair(pools[i]);
            (uint112 reserve0, uint112 reserve1,) = pair.getReserves();

            address token0 = pair.token0();
            (uint256 reserveIn, uint256 reserveOut) = tokens[i] == token0
                ? (uint256(reserve0), uint256(reserve1))
                : (uint256(reserve1), uint256(reserve0));

            uint256 amountOut = getAmountOut(currentAmount, reserveIn, reserveOut);

            // Transfer tokens to the pair, then call swap
            IERC20(tokens[i]).transfer(address(pair), currentAmount);

            (uint256 amount0Out, uint256 amount1Out) = tokens[i] == token0
                ? (uint256(0), amountOut)
                : (amountOut, uint256(0));

            pair.swap(amount0Out, amount1Out, address(this), "");
            currentAmount = amountOut;
        }

        // Repay the flash swap: send tokens[0] back to the first pool.
        // The repayment amount is amountIn (the original amount we "owed").
        // Due to the 0.3% fee, we actually need to repay slightly more than
        // what corresponds to the output we received:
        //   repayAmount = (reserveIn * amountOut * 1000) / ((reserveOut - amountOut) * 997) + 1
        // But since we structured the swap correctly, amountIn IS the repay amount.
        uint256 finalBalance = IERC20(tokens[0]).balanceOf(address(this));

        if (finalBalance < amountIn + minProfit) {
            revert CycleNotProfitable(finalBalance, amountIn + minProfit);
        }

        // Repay the first pool
        IERC20(tokens[0]).transfer(pools[0], amountIn);

        // Remaining profit stays in this contract (owner can withdraw)
    }

    /// @notice Withdraw accumulated profits
    function withdraw(address token) external onlyOwner {
        uint256 balance = IERC20(token).balanceOf(address(this));
        if (balance > 0) {
            IERC20(token).transfer(owner, balance);
        }
    }

    /// @notice Batch validate multiple cycles (read-only)
    function batchValidate(
        address[][] calldata tokenArrays,
        address[][] calldata poolArrays,
        uint256[] calldata amountsIn
    ) external view returns (uint256[] memory profits, bool[] memory profitable) {
        uint256 n = tokenArrays.length;
        profits = new uint256[](n);
        profitable = new bool[](n);

        for (uint256 i = 0; i < n; i++) {
            try this.validateCycle(tokenArrays[i], poolArrays[i], amountsIn[i]) returns (uint256 p) {
                profits[i] = p;
                profitable[i] = true;
            } catch {
                profits[i] = 0;
                profitable[i] = false;
            }
        }
    }
}
