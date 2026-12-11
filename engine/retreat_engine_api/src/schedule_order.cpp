#include "retreat_engine_api/schedule_order.hpp"

#include <map>
#include <set>
#include <string>
#include <utility>

namespace retreat::engine_api {

namespace {

using Edge = std::pair<std::size_t, std::size_t>;  // (runs first, runs second), system indices

struct Graph {
    std::map<std::string, std::size_t, std::less<>> system_index;
    std::map<std::string, std::vector<std::size_t>, std::less<>> set_members;
    std::set<Edge> edges;
};

std::string unknown_message(Schedule schedule, std::string_view owner, std::string_view reference,
                            std::string_view how) {
    return "`" + std::string(owner) + "` is ordered " + std::string(how) + " `" + std::string(reference) +
           "`, which is neither a system nor a declared set of schedule " + std::string(schedule_name(schedule)) +
           "; declare the set with App::declare_set or fix the id";
}

// The systems a name stands for: itself, or every member of the set.
std::expected<std::vector<std::size_t>, std::string> resolve(const Graph& graph, Schedule schedule,
                                                             std::string_view owner, std::string_view reference,
                                                             std::string_view how) {
    if (const auto system = graph.system_index.find(reference); system != graph.system_index.end()) {
        return std::vector<std::size_t>{system->second};
    }
    if (const auto set = graph.set_members.find(reference); set != graph.set_members.end()) {
        return set->second;
    }
    return std::unexpected(unknown_message(schedule, owner, reference, how));
}

void add_edges(Graph& graph, const std::vector<std::size_t>& first, const std::vector<std::size_t>& second) {
    for (const std::size_t before : first) {
        for (const std::size_t after : second) {
            if (before != after) {
                graph.edges.emplace(before, after);
            }
        }
    }
}

// Ids along one cycle among the systems that could not be placed.
std::string describe_cycle(std::span<const SystemDesc> systems, const std::set<Edge>& edges,
                           const std::vector<bool>& placed) {
    std::size_t start = 0;
    while (placed[start]) {
        ++start;
    }
    std::vector<std::size_t> path;
    std::vector<bool> on_path(systems.size(), false);
    std::size_t current = start;
    // Every unplaced system has an unplaced predecessor; walk predecessors until one repeats.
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
    std::string text = "`" + systems[current].id + "`";
    std::size_t position = 0;
    while (path[position] != current) {
        ++position;
    }
    for (std::size_t step = path.size(); step > position + 1; --step) {
        text += " -> `" + systems[path[step - 1]].id + "`";
    }
    text += " -> `" + systems[current].id + "`";
    return text;
}

}  // namespace

std::expected<std::vector<std::size_t>, AppError> compute_system_order(Schedule schedule,
                                                                       std::span<const SystemDesc> systems,
                                                                       std::span<const SetDesc> sets) {
    Graph graph;
    for (std::size_t index = 0; index < systems.size(); ++index) {
        graph.system_index.emplace(systems[index].id, index);
    }
    for (const SetDesc& set : sets) {
        graph.set_members[set.id];
    }
    const auto fail = [](AppErrorCode code, std::string message) {
        return std::unexpected(AppError{.code = code, .message = std::move(message)});
    };
    for (std::size_t index = 0; index < systems.size(); ++index) {
        for (const std::string& set : systems[index].in_sets) {
            const auto members = graph.set_members.find(set);
            if (members == graph.set_members.end()) {
                return fail(AppErrorCode::UnknownReference, "system `" + systems[index].id + "` is in set `" + set +
                                                                "`, which is not declared in schedule " +
                                                                std::string(schedule_name(schedule)) +
                                                                "; declare it with App::declare_set");
            }
            members->second.push_back(index);
        }
    }
    const auto order_against = [&](const std::vector<std::size_t>& self, std::string_view owner,
                                   const std::vector<std::string>& after,
                                   const std::vector<std::string>& before) -> std::expected<void, AppError> {
        for (const std::string& reference : after) {
            const auto other = resolve(graph, schedule, owner, reference, "after");
            if (!other) {
                return std::unexpected(AppError{.code = AppErrorCode::UnknownReference, .message = other.error()});
            }
            add_edges(graph, *other, self);
        }
        for (const std::string& reference : before) {
            const auto other = resolve(graph, schedule, owner, reference, "before");
            if (!other) {
                return std::unexpected(AppError{.code = AppErrorCode::UnknownReference, .message = other.error()});
            }
            add_edges(graph, self, *other);
        }
        return {};
    };
    for (std::size_t index = 0; index < systems.size(); ++index) {
        const auto ok = order_against({index}, systems[index].id, systems[index].after, systems[index].before);
        if (!ok) {
            return std::unexpected(ok.error());
        }
    }
    for (const SetDesc& set : sets) {
        const auto ok = order_against(graph.set_members[set.id], set.id, set.after, set.before);
        if (!ok) {
            return std::unexpected(ok.error());
        }
    }

    // Kahn's algorithm; of the systems that can run, the earliest registered goes first.
    std::vector<std::size_t> waiting_for(systems.size(), 0);
    for (const auto& [first, second] : graph.edges) {
        ++waiting_for[second];
    }
    std::set<std::size_t> ready;
    for (std::size_t index = 0; index < systems.size(); ++index) {
        if (waiting_for[index] == 0) {
            ready.insert(index);
        }
    }
    std::vector<std::size_t> order;
    order.reserve(systems.size());
    std::vector<bool> placed(systems.size(), false);
    while (!ready.empty()) {
        const std::size_t next = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(next);
        placed[next] = true;
        for (auto edge = graph.edges.lower_bound(Edge{next, 0}); edge != graph.edges.end() && edge->first == next;
             ++edge) {
            if (--waiting_for[edge->second] == 0) {
                ready.insert(edge->second);
            }
        }
    }
    if (order.size() != systems.size()) {
        return fail(AppErrorCode::OrderCycle, "the order of schedule " + std::string(schedule_name(schedule)) +
                                                  " has a cycle: " + describe_cycle(systems, graph.edges, placed) +
                                                  "; remove one of the after/before rules");
    }
    return order;
}

}  // namespace retreat::engine_api
