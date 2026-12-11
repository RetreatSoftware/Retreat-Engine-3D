#include "retreat_engine_api/schedule_order.hpp"

#include <map>
#include <set>
#include <string>
#include <utility>

namespace retreat::engine_api {

namespace {

// The ordering graph. Nodes 0..2*sets-1 are the sets' entry and exit nodes (set k: 2k and 2k+1), then one node
// per system. A set is a pair of nodes with its members between them, so an order that passes through a set
// holds even when the set has no members. Set nodes come first so that, being free pass-throughs, they never
// change which system the registration-order tie-break picks.
using Edge = std::pair<std::size_t, std::size_t>;  // (runs first, runs second), node indices

struct Graph {
    std::map<std::string, std::size_t, std::less<>> system_node;
    std::map<std::string, std::size_t, std::less<>> set_enter;  // exit node is enter + 1
    std::set<Edge> edges;
    std::size_t node_count = 0;
};

std::string unknown_message(Schedule schedule, std::string_view owner, std::string_view reference,
                            std::string_view how) {
    return "`" + std::string(owner) + "` is ordered " + std::string(how) + " `" + std::string(reference) +
           "`, which is neither a system nor a declared set of schedule " + std::string(schedule_name(schedule)) +
           "; declare the set with App::declare_set or fix the id";
}

// The node something must run after (its exit) or before (its entry): a system's own node, or the set's.
std::expected<std::size_t, std::string> resolve(const Graph& graph, Schedule schedule, std::string_view owner,
                                                std::string_view reference, std::string_view how, bool want_exit) {
    if (const auto system = graph.system_node.find(reference); system != graph.system_node.end()) {
        return system->second;
    }
    if (const auto set = graph.set_enter.find(reference); set != graph.set_enter.end()) {
        return want_exit ? set->second + 1 : set->second;
    }
    return std::unexpected(unknown_message(schedule, owner, reference, how));
}

std::string node_label(std::span<const SystemDesc> systems, std::span<const SetDesc> sets, std::size_t node) {
    const std::size_t set_nodes = sets.size() * 2;
    if (node < set_nodes) {
        return "set `" + sets[node / 2].id + "`";
    }
    return "`" + systems[node - set_nodes].id + "`";
}

// Labels along one cycle among the nodes that could not be placed.
std::string describe_cycle(std::span<const SystemDesc> systems, std::span<const SetDesc> sets,
                           const std::set<Edge>& edges, const std::vector<bool>& placed) {
    std::size_t start = 0;
    while (placed[start]) {
        ++start;
    }
    std::vector<std::size_t> path;
    std::vector<bool> on_path(placed.size(), false);
    std::size_t current = start;
    // Every unplaced node has an unplaced predecessor; walk predecessors until one repeats.
    while (!on_path[current]) {
        on_path[current] = true;
        path.push_back(current);
        std::size_t next = current;
        for (const auto& [first, second] : edges) {
            if (second == current && !placed[first]) {
                next = first;
                break;
            }
        }
        current = next;
    }
    // `path` follows predecessors, so the cycle in running order is `current` then the later path entries reversed.
    std::string text = node_label(systems, sets, current);
    std::size_t position = 0;
    while (path[position] != current) {
        ++position;
    }
    for (std::size_t step = path.size(); step > position + 1; --step) {
        text += " -> " + node_label(systems, sets, path[step - 1]);
    }
    text += " -> " + node_label(systems, sets, current);
    return text;
}

}  // namespace

std::expected<std::vector<std::size_t>, AppError> compute_system_order(Schedule schedule,
                                                                       std::span<const SystemDesc> systems,
                                                                       std::span<const SetDesc> sets) {
    Graph graph;
    const std::size_t set_nodes = sets.size() * 2;
    graph.node_count = set_nodes + systems.size();
    for (std::size_t index = 0; index < sets.size(); ++index) {
        graph.set_enter.emplace(sets[index].id, index * 2);
        graph.edges.emplace(index * 2, index * 2 + 1);
    }
    for (std::size_t index = 0; index < systems.size(); ++index) {
        graph.system_node.emplace(systems[index].id, set_nodes + index);
    }
    const auto fail = [](AppErrorCode code, std::string message) {
        return std::unexpected(AppError{.code = code, .message = std::move(message)});
    };
    for (std::size_t index = 0; index < systems.size(); ++index) {
        for (const std::string& set : systems[index].in_sets) {
            const auto found = graph.set_enter.find(set);
            if (found == graph.set_enter.end()) {
                return fail(AppErrorCode::UnknownReference, "system `" + systems[index].id + "` is in set `" + set +
                                                                "`, which is not declared in schedule " +
                                                                std::string(schedule_name(schedule)) +
                                                                "; declare it with App::declare_set");
            }
            graph.edges.emplace(found->second, set_nodes + index);
            graph.edges.emplace(set_nodes + index, found->second + 1);
        }
    }
    // `self_in` / `self_out`: the node that must come after what this is `after`, and before what it is `before`.
    const auto order_against = [&](std::size_t self_in, std::size_t self_out, std::string_view owner,
                                   const std::vector<std::string>& after,
                                   const std::vector<std::string>& before) -> std::expected<void, AppError> {
        for (const std::string& reference : after) {
            const auto other = resolve(graph, schedule, owner, reference, "after", true);
            if (!other) {
                return std::unexpected(AppError{.code = AppErrorCode::UnknownReference, .message = other.error()});
            }
            if (*other != self_in) {
                graph.edges.emplace(*other, self_in);
            }
        }
        for (const std::string& reference : before) {
            const auto other = resolve(graph, schedule, owner, reference, "before", false);
            if (!other) {
                return std::unexpected(AppError{.code = AppErrorCode::UnknownReference, .message = other.error()});
            }
            if (*other != self_out) {
                graph.edges.emplace(self_out, *other);
            }
        }
        return {};
    };
    for (std::size_t index = 0; index < systems.size(); ++index) {
        const std::size_t node = set_nodes + index;
        const auto ok = order_against(node, node, systems[index].id, systems[index].after, systems[index].before);
        if (!ok) {
            return std::unexpected(ok.error());
        }
    }
    for (std::size_t index = 0; index < sets.size(); ++index) {
        const auto ok = order_against(index * 2, index * 2 + 1, sets[index].id, sets[index].after, sets[index].before);
        if (!ok) {
            return std::unexpected(ok.error());
        }
    }

    // Kahn's algorithm; of the nodes that can run, the lowest index goes first (set nodes, then systems in
    // registration order).
    std::vector<std::size_t> waiting_for(graph.node_count, 0);
    for (const auto& [first, second] : graph.edges) {
        ++waiting_for[second];
    }
    std::set<std::size_t> ready;
    for (std::size_t node = 0; node < graph.node_count; ++node) {
        if (waiting_for[node] == 0) {
            ready.insert(node);
        }
    }
    std::vector<std::size_t> order;
    order.reserve(systems.size());
    std::vector<bool> placed(graph.node_count, false);
    std::size_t placed_count = 0;
    while (!ready.empty()) {
        const std::size_t next = *ready.begin();
        ready.erase(ready.begin());
        ++placed_count;
        placed[next] = true;
        if (next >= set_nodes) {
            order.push_back(next - set_nodes);
        }
        for (auto edge = graph.edges.lower_bound(Edge{next, 0}); edge != graph.edges.end() && edge->first == next;
             ++edge) {
            if (--waiting_for[edge->second] == 0) {
                ready.insert(edge->second);
            }
        }
    }
    if (placed_count != graph.node_count) {
        return fail(AppErrorCode::OrderCycle,
                    "the order of schedule " + std::string(schedule_name(schedule)) + " has a cycle: " +
                        describe_cycle(systems, sets, graph.edges, placed) + "; remove one of the after/before rules");
    }
    return order;
}

}  // namespace retreat::engine_api
