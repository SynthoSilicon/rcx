#pragma once
// Finished designs made up at random, whose nets need known route factors.

#include "chip.hpp"

#include "rcx/route_factors.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <unistd.h>
#include <vector>

namespace rcx::test
{
    // For plain_model()'s layers, with wires on M2 to M4 and tracks of 0.2 um.
    // Of the parts, M1 and what is above M4 aren't used.
    inline RoutedNets made_up(unsigned seed, std::size_t count, const Model &model, const std::string &design)
    {
        RoutedNets nets{.design = design, .model_sum = checksum(model, {}), .track_um = 0.2, .track_layer = 1, .wire_layers = {1, 2, 3}};
        for (const ModelLayer &layer : model.layers)
            nets.layers.push_back(layer.name);
        for (const ModelVia &via : model.vias)
            nets.vias.push_back({via.name});
        nets.sources = {{.path = design + ".spef", .changed = "2026-12-24 14:05", .sum = "0123456789abcdef"}};
        std::mt19937 random(seed);
        std::uniform_real_distribution<double> any(0.1, 1.0);
        for (std::size_t i = 0; i < count; ++i)
        {
            RoutedNet net{.name = design + "_net_" + std::to_string(i), .length_um = 0.0};
            for (const std::uint32_t layer : nets.wire_layers)
            {
                const double um = 100.0 * any(random) * any(random);
                net.length_um += um;
                net.parts.emplace_back(layer, NetRc{.ohms = 2.0 * um, .ground_femtofarads = 0.1 * any(random) * um, .coupling_femtofarads = 0.1 * any(random) * um});
            }
            for (const std::uint32_t via : {8U, 9U, 10U})
                net.parts.emplace_back(via, NetRc{.ohms = 100.0 * double(1 + random() % 3), .ground_femtofarads = double(1 + random() % 3)});
            nets.nets.push_back(std::move(net));
        }
        return nets;
    }

    // Has every net extracted with what these factors make of its estimate.
    inline void extract_with(RoutedNets &nets, const PartFactors &factors)
    {
        for (RoutedNet &net : nets.nets)
            net.extracted = estimated(net, factors);
    }

    // Made up as if from global routes, which one net in five of the design has none
    // of.
    inline RoutedNets made_up_from_routes(unsigned seed, std::size_t count, const Model &model, const std::string &design)
    {
        RoutedNets nets = made_up(seed, count, model, design);
        nets.from_routes = true;
        nets.routers = {"router"};
        nets.unrouted = count / 4;
        return nets;
    }

    // The factors of 1 of every part, to change some of.
    inline PartFactors ones(const RoutedNets &nets) { return PartFactors(nets.part_count()); }

    // A directory for files of such designs.
    struct FinishedFiles
    {
        std::filesystem::path directory = std::filesystem::temp_directory_path() / ("rcx_finished_" + std::to_string(getpid()));

        FinishedFiles() { std::filesystem::create_directories(directory); }
        ~FinishedFiles()
        {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
        }

        std::string write(const RoutedNets &nets)
        {
            const std::string path = (directory / (nets.design + ".nets")).string();
            std::ofstream out(path);
            write_routed_nets(nets, out);
            return path;
        }
    };
}
