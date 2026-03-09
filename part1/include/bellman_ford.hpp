#pragma once

#include "graph.hpp"
#include "amm.hpp"

#include <vector>
#include <limits>
#include <algorithm>
#include <unordered_set>
#include <unordered_map>
#include <iostream>
#include <functional>

namespace bellman_ford {

struct Cycle {
    std::vector<int> token_indices;  // token indices forming the cycle (first == last)
    std::vector<int> pool_indices;   // pool used at each hop
    std::vector<amm::HopParams> hops;
    double log_weight_sum;           // sum of -log weights (negative = profitable)
};

// Run Bellman-Ford from a single source to identify nodes reachable via negative cycles.
// Returns the set of node indices that are on or downstream of a negative cycle.
std::unordered_set<int> detect_negative_cycle_nodes(
    const graph::Graph& g,
    int source,
    int max_depth
) {
    int V = static_cast<int>(g.tokens.size());
    const double INF = std::numeric_limits<double>::max() / 2.0;

    std::vector<double> dist(V, INF);
    dist[source] = 0.0;

    // Relax for max_depth+2 passes -- enough to propagate through cycles we care about
    int passes = std::min(V - 1, 2 * max_depth + 5);
    for (int iter = 0; iter < passes; ++iter) {
        bool updated = false;
        for (int u = 0; u < V; ++u) {
            if (dist[u] >= INF) continue;
            for (const auto& edge : g.adj[u]) {
                double new_dist = dist[u] + edge.weight;
                if (new_dist < dist[edge.to] - 1e-12) {
                    dist[edge.to] = new_dist;
                    updated = true;
                }
            }
        }
        if (!updated) break;
    }

    // Detection pass
    std::unordered_set<int> cycle_nodes;
    for (int u = 0; u < V; ++u) {
        if (dist[u] >= INF) continue;
        for (const auto& edge : g.adj[u]) {
            if (dist[u] + edge.weight < dist[edge.to] - 1e-9) {
                cycle_nodes.insert(u);
                cycle_nodes.insert(edge.to);
            }
        }
    }

    return cycle_nodes;
}

// Enumerate all simple cycles of length <= max_len starting and ending at `start`.
// Uses DFS with visited tracking. Only explores nodes in `candidate_nodes` for efficiency.
void enumerate_cycles_from(
    const graph::Graph& g,
    int start,
    int max_len,
    const std::unordered_set<int>& candidate_nodes,
    std::vector<Cycle>& out_cycles,
    std::unordered_set<std::string>& seen_signatures
) {
    // DFS state: current path of (token_index, edge used)
    struct Frame {
        int node;
        int pool_idx;
        double reserve_in;
        double reserve_out;
        double weight;
    };

    std::vector<Frame> path;
    std::vector<bool> visited(g.tokens.size(), false);
    visited[start] = true;

    // Iterative DFS using explicit stack
    // Stack holds: (node_index, edge_iterator_position, accumulated_log_weight)
    struct StackEntry {
        int node;
        size_t edge_idx;
    };

    std::vector<StackEntry> stack;
    stack.push_back({start, 0});

    while (!stack.empty()) {
        auto& top = stack.back();

        if (top.edge_idx >= g.adj[top.node].size()) {
            // Backtrack
            stack.pop_back();
            if (!path.empty()) {
                visited[path.back().node] = false;
                path.pop_back();
            }
            continue;
        }

        const auto& edge = g.adj[top.node][top.edge_idx];
        ++top.edge_idx;

        // Check if this edge closes the cycle back to start
        if (edge.to == start && !path.empty()) {
            // Compute total log weight
            double log_sum = edge.weight;
            for (const auto& f : path) log_sum += f.weight;

            if (log_sum < -1e-9) {
                // Build cycle
                Cycle c;
                c.token_indices.push_back(start);
                for (const auto& f : path) c.token_indices.push_back(f.node);
                c.token_indices.push_back(start);

                // Canonical signature for dedup
                std::vector<int> body(c.token_indices.begin(), c.token_indices.end() - 1);
                auto min_it = std::min_element(body.begin(), body.end());
                std::rotate(body.begin(), min_it, body.end());
                std::string sig;
                for (int t : body) sig += std::to_string(t) + ",";
                if (seen_signatures.count(sig)) continue;
                seen_signatures.insert(sig);

                for (const auto& f : path) {
                    c.pool_indices.push_back(f.pool_idx);
                    c.hops.push_back({f.reserve_in, f.reserve_out});
                }
                c.pool_indices.push_back(edge.pool_idx);
                c.hops.push_back({edge.reserve_in, edge.reserve_out});
                c.log_weight_sum = log_sum;

                out_cycles.push_back(std::move(c));
            }
            continue;
        }

        // Don't explore further if we've hit max depth
        if (static_cast<int>(path.size()) >= max_len - 1) continue;

        // Only explore nodes in our candidate set
        if (!candidate_nodes.count(edge.to)) continue;

        // Don't revisit
        if (visited[edge.to]) continue;

        // Explore this neighbor
        visited[edge.to] = true;
        path.push_back({edge.to, edge.pool_idx, edge.reserve_in, edge.reserve_out, edge.weight});
        stack.push_back({edge.to, 0});
    }
}

// Main entry point: detect negative cycles with Bellman-Ford, then enumerate them.
std::vector<Cycle> detect_all_cycles(
    const graph::Graph& g,
    const std::vector<int>& sources,
    int max_cycle_len = 5
) {
    // Phase 1: Bellman-Ford detection from all sources to find candidate nodes
    std::unordered_set<int> all_cycle_nodes;
    for (int src : sources) {
        auto nodes = detect_negative_cycle_nodes(g, src, max_cycle_len);
        all_cycle_nodes.insert(nodes.begin(), nodes.end());
    }
    std::cout << "Bellman-Ford detected " << all_cycle_nodes.size()
              << " nodes involved in negative cycles\n";

    // Phase 2: Enumerate short cycles from high-value starting points.
    // Focus on source nodes and high-connectivity cycle nodes.
    std::vector<std::pair<int, int>> start_nodes;
    for (int src : sources) {
        if (all_cycle_nodes.count(src)) {
            start_nodes.push_back({static_cast<int>(g.adj[src].size()), src});
        }
    }
    // Add top-connectivity cycle nodes as additional starting points
    for (int node : all_cycle_nodes) {
        start_nodes.push_back({static_cast<int>(g.adj[node].size()), node});
    }
    std::sort(start_nodes.rbegin(), start_nodes.rend());

    // Limit starting points to avoid combinatorial explosion
    int max_starts = std::min(static_cast<int>(start_nodes.size()), 200);

    std::vector<Cycle> all_cycles;
    std::unordered_set<std::string> seen_sigs;

    for (int i = 0; i < max_starts; ++i) {
        int node = start_nodes[i].second;
        enumerate_cycles_from(g, node, max_cycle_len, all_cycle_nodes, all_cycles, seen_sigs);
    }

    return all_cycles;
}

} // namespace bellman_ford
