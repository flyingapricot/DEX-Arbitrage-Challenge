#pragma once

#include "json.hpp"
#include "amm.hpp"

#include <string>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <iostream>
#include <cmath>
#include <algorithm>

namespace graph {

using json = nlohmann::json;

struct Pool {
    std::string id;
    std::string token0;
    std::string token1;
    double reserve0;
    double reserve1;
    double reserve_usd;
    int decimals0;
    int decimals1;
};

// Directed edge: swapping token_in for token_out via a pool
struct Edge {
    int to;              // target token index
    int pool_idx;        // index into pools vector
    double reserve_in;   // reserve of the input token in this pool
    double reserve_out;  // reserve of the output token in this pool
    double weight;       // -log(marginal_rate) for Bellman-Ford
};

struct Graph {
    std::vector<Pool> pools;
    std::vector<std::string> tokens;                    // index -> token address
    std::unordered_map<std::string, int> token_index;   // token address -> index
    std::vector<std::vector<Edge>> adj;                 // adjacency list

    int get_or_create_token(const std::string& addr) {
        auto it = token_index.find(addr);
        if (it != token_index.end()) return it->second;
        int idx = static_cast<int>(tokens.size());
        token_index[addr] = idx;
        tokens.push_back(addr);
        adj.emplace_back();
        return idx;
    }

    // Load pools from JSON, filter by minimum USD liquidity, build the directed graph.
    // Each pool creates two directed edges (one per swap direction).
    void load_from_json(const std::string& path, double min_reserve_usd) {
        std::ifstream file(path);
        if (!file.is_open()) {
            std::cerr << "Error: cannot open " << path << "\n";
            return;
        }

        json data;
        std::cout << "Loading pool data..." << std::flush;
        file >> data;
        std::cout << " parsed " << data.size() << " pools\n";

        int filtered_count = 0;
        for (const auto& p : data) {
            double reserve_usd = std::stod(p["reserveUSD"].get<std::string>());
            if (reserve_usd < min_reserve_usd) continue;

            Pool pool;
            pool.id = p["id"].get<std::string>();
            pool.token0 = p["token0"]["id"].get<std::string>();
            pool.token1 = p["token1"]["id"].get<std::string>();
            pool.reserve0 = std::stod(p["reserve0"].get<std::string>());
            pool.reserve1 = std::stod(p["reserve1"].get<std::string>());
            pool.reserve_usd = reserve_usd;
            pool.decimals0 = std::stoi(p["token0"]["decimals"].get<std::string>());
            pool.decimals1 = std::stoi(p["token1"]["decimals"].get<std::string>());

            if (pool.reserve0 <= 0 || pool.reserve1 <= 0) continue;

            int pool_idx = static_cast<int>(pools.size());
            pools.push_back(pool);

            int t0 = get_or_create_token(pool.token0);
            int t1 = get_or_create_token(pool.token1);

            // Edge: token0 -> token1 (swap token0 in, get token1 out)
            double rate_0to1 = amm::marginal_rate(pool.reserve0, pool.reserve1);
            double w_0to1 = (rate_0to1 > 0) ? -std::log(rate_0to1) : 1e18;

            // Edge: token1 -> token0 (swap token1 in, get token0 out)
            double rate_1to0 = amm::marginal_rate(pool.reserve1, pool.reserve0);
            double w_1to0 = (rate_1to0 > 0) ? -std::log(rate_1to0) : 1e18;

            adj[t0].push_back({t1, pool_idx, pool.reserve0, pool.reserve1, w_0to1});
            adj[t1].push_back({t0, pool_idx, pool.reserve1, pool.reserve0, w_1to0});

            ++filtered_count;
        }

        std::cout << "Graph built: " << tokens.size() << " tokens, "
                  << filtered_count << " pools (filtered from " << data.size()
                  << " by reserveUSD >= " << min_reserve_usd << ")\n";
    }
};

} // namespace graph
