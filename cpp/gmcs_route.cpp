#include "include/wayfinder_core.hpp"

#include <iostream>

int main(int argc, char** argv) {
    try {
        bool accessible = false;
        std::string graph_file = (wayfinder::project_root_from_executable(argv[0]) / "backend" / "sdsu_campus_graph.json").string();
        std::vector<std::string> positional;
        for (int i = 1; i < argc; ++i) {
            const std::string argument = argv[i];
            if (argument == "--accessible") {
                accessible = true;
            } else if (argument == "--graph" && i + 1 < argc) {
                graph_file = argv[++i];
            } else if (argument == "--help" || argument == "-h") {
                std::cout << "Usage: gmcs_route [--accessible] [--graph FILE] START GOAL\n";
                return 0;
            } else {
                positional.push_back(argument);
            }
        }
        if (positional.size() != 2) throw std::runtime_error("two inputs are required: START GOAL");

        wayfinder::Graph graph;
        graph.load(graph_file);
        const auto route = graph.route(positional[0], positional[1], accessible);
        std::cout << wayfinder::cli_result(graph, route).dump(2) << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "gmcs_route: " << error.what() << "\n";
        return 2;
    }
}
