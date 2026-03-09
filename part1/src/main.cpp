#include "graph.hpp"
#include "bellman_ford.hpp"
#include "amm.hpp"
#include "json.hpp"

#include <iostream>
#include <fstream>
#include <vector>
#include <algorithm>
#include <iomanip>
#include <string>
#include <filesystem>

using json = nlohmann::json;

static const std::string WETH = "0xc02aaa39b223fe8d0a0e5c4f27ead9083c756cc2";

struct RankedCycle {
    bellman_ford::Cycle cycle;
    double optimal_input;
    double expected_output;
    double profit;
    double profit_pct;
};

// Select source nodes: WETH + top liquidity tokens that appear in many filtered pools
std::vector<int> select_sources(const graph::Graph& g, int max_sources = 20) {
    std::vector<int> sources;

    auto it = g.token_index.find(WETH);
    if (it != g.token_index.end()) {
        sources.push_back(it->second);
    }

    // Rank tokens by number of edges (connectivity) as a proxy for importance
    std::vector<std::pair<int, int>> token_degree;
    for (int i = 0; i < static_cast<int>(g.adj.size()); ++i) {
        token_degree.push_back({static_cast<int>(g.adj[i].size()), i});
    }
    std::sort(token_degree.rbegin(), token_degree.rend());

    for (const auto& [degree, idx] : token_degree) {
        if (static_cast<int>(sources.size()) >= max_sources) break;
        bool already = false;
        for (int s : sources) {
            if (s == idx) { already = true; break; }
        }
        if (!already) sources.push_back(idx);
    }

    return sources;
}

void print_top10(const std::vector<RankedCycle>& ranked, const graph::Graph& g) {
    std::cout << "\n" << std::string(100, '=') << "\n";
    std::cout << "TOP-10 MOST PROFITABLE ARBITRAGE CYCLES\n";
    std::cout << std::string(100, '=') << "\n\n";

    int count = std::min(static_cast<int>(ranked.size()), 10);
    for (int i = 0; i < count; ++i) {
        const auto& rc = ranked[i];
        int hops = static_cast<int>(rc.cycle.token_indices.size()) - 1;

        std::cout << "Rank #" << (i + 1) << "\n";
        std::cout << "  Cycle (" << hops << " hops): ";
        for (size_t j = 0; j < rc.cycle.token_indices.size(); ++j) {
            std::string addr = g.tokens[rc.cycle.token_indices[j]];
            std::cout << addr.substr(0, 8) << "...";
            if (j < rc.cycle.token_indices.size() - 1) std::cout << " -> ";
        }
        std::cout << "\n";

        std::cout << "  Pools: ";
        for (size_t j = 0; j < rc.cycle.pool_indices.size(); ++j) {
            std::string addr = g.pools[rc.cycle.pool_indices[j]].id;
            std::cout << addr.substr(0, 8) << "...";
            if (j < rc.cycle.pool_indices.size() - 1) std::cout << " -> ";
        }
        std::cout << "\n";

        std::cout << std::fixed << std::setprecision(8);
        std::cout << "  Optimal input:  " << rc.optimal_input << "\n";
        std::cout << "  Expected output: " << rc.expected_output << "\n";
        std::cout << "  Profit:          " << rc.profit
                  << " (" << std::setprecision(4) << rc.profit_pct << "%)\n";
        std::cout << "\n";
    }
}

void write_json_output(const std::vector<RankedCycle>& ranked, const graph::Graph& g,
                       const std::string& output_path) {
    json output = json::array();

    int count = std::min(static_cast<int>(ranked.size()), 10);
    for (int i = 0; i < count; ++i) {
        const auto& rc = ranked[i];
        json entry;

        json cycle_arr = json::array();
        for (int idx : rc.cycle.token_indices) {
            cycle_arr.push_back(g.tokens[idx]);
        }

        json pools_arr = json::array();
        for (int idx : rc.cycle.pool_indices) {
            pools_arr.push_back(g.pools[idx].id);
        }

        entry["cycle"] = cycle_arr;
        entry["pools"] = pools_arr;
        entry["optimal_input"] = rc.optimal_input;
        entry["expected_output"] = rc.expected_output;
        entry["expected_profit"] = rc.profit;
        entry["profit_pct"] = rc.profit_pct;

        output.push_back(entry);
    }

    std::ofstream file(output_path);
    file << output.dump(2) << "\n";
    std::cout << "Results written to " << output_path << "\n";
}

int main(int argc, char* argv[]) {
    std::string pools_path = "../../v2pools.json";
    std::string output_path = "output/top10.json";
    double min_reserve_usd = 1000.0;

    if (argc > 1) pools_path = argv[1];
    if (argc > 2) min_reserve_usd = std::stod(argv[2]);

    // Step 1: Load and build graph
    graph::Graph g;
    g.load_from_json(pools_path, min_reserve_usd);

    if (g.tokens.empty()) {
        std::cerr << "No tokens loaded. Check the data path.\n";
        return 1;
    }

    // Step 2: Select source nodes for Bellman-Ford
    auto sources = select_sources(g);
    std::cout << "Running Bellman-Ford from " << sources.size() << " source nodes...\n";

    // Step 3: Detect negative cycles
    auto cycles = bellman_ford::detect_all_cycles(g, sources, 5);
    std::cout << "Found " << cycles.size() << " unique candidate cycles\n";

    // Step 4: For each cycle, compute optimal trade size and expected profit
    std::vector<RankedCycle> ranked;
    for (auto& c : cycles) {
        amm::RationalParams params = amm::build_rational(c.hops);
        double x_opt = amm::optimal_input(params);
        if (x_opt <= 0) continue;

        // Validate with forward simulation
        double output = amm::simulate_cycle(c.hops, x_opt);
        double profit = output - x_opt;
        if (profit <= 0) continue;

        double profit_pct = (profit / x_opt) * 100.0;
        ranked.push_back({std::move(c), x_opt, output, profit, profit_pct});
    }

    // Step 5: Sort by absolute profit (descending)
    std::sort(ranked.begin(), ranked.end(),
              [](const RankedCycle& a, const RankedCycle& b) {
                  return a.profit > b.profit;
              });

    std::cout << "Profitable cycles after validation: " << ranked.size() << "\n";

    // Step 6: Output results
    std::filesystem::create_directories(std::filesystem::path(output_path).parent_path());
    print_top10(ranked, g);
    write_json_output(ranked, g, output_path);

    return 0;
}
