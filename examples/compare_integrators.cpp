#include "scene.hpp"
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

using namespace orbitsimlite;

int main(int argc, char **argv) {
    try {
        if (argc > 2)
            throw std::runtime_error("Usage: compare_integrators [results.csv]");
        std::ofstream csv;
        if (argc == 2) {
            csv.open(argv[1]);
            if (!csv)
                throw std::runtime_error("Cannot open comparison CSV.");
            csv << "method,dt,rtol,position_error,relative_energy_drift,momentum_change,angular_momentum_"
                   "change,accepted,rejected,milliseconds\n";
        }
        std::cout << "Apsilume S4: equal-mass circular binary, G=1, final time=2\n"
                  << "Exact right-body position = (cos(1), sin(1), 0). No collisions.\n"
                  << "Lower position error is better; runtime is a single local measurement, not a rigorous "
                     "benchmark.\n\n"
                  << std::left << std::setw(20) << "Method" << std::setw(9) << "dt" << std::setw(15)
                  << "Position error" << std::setw(15) << "Energy drift" << std::setw(12) << "Accepted"
                  << std::setw(12) << "Rejected" << "Time ms\n";
        for (auto method : {Integrator::Euler, Integrator::RK4, Integrator::Verlet, Integrator::AdaptiveRK4})
            for (double timestep : {.2, .1, .05}) {
                Simulator simulation(1, timestep, method);
                simulation.add_body(Body(1, {-1, 0}, {0, -.5}, 1, 0));
                simulation.add_body(Body(1, {1, 0}, {0, .5}, 1, 0));
                simulation.conservation();
                int accepted = 0, rejected = 0;
                const auto start = std::chrono::steady_clock::now();
                for (int step = 0; step < int(std::round(2 / timestep)); ++step) {
                    simulation.step();
                    accepted += simulation.step_statistics().accepted;
                    rejected += simulation.step_statistics().rejected;
                }
                const double milliseconds =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                        .count();
                const double position_error =
                    Vec3::distance(simulation.get_bodies()[1].pos, {std::cos(1.0), std::sin(1.0)});
                const auto report = simulation.conservation();
                const double drift = report.relative_energy_change.value_or(0);
                std::cout << std::left << std::setw(20) << integrator_name(method) << std::setw(9) << timestep
                          << std::scientific << std::setprecision(5) << std::setw(15) << position_error
                          << std::setw(15) << drift << std::defaultfloat << std::setw(12) << accepted
                          << std::setw(12) << rejected << milliseconds << '\n';
                if (csv.is_open())
                    csv << std::setprecision(17) << integrator_name(method) << ',' << timestep << ','
                        << simulation.get_adaptive_settings().relative_tolerance << ',' << position_error
                        << ',' << drift << ',' << report.momentum_change << ','
                        << report.angular_momentum_change << ',' << accepted << ',' << rejected << ','
                        << milliseconds << '\n';
            }
        if (csv.is_open()) {
            csv.flush();
            if (!csv)
                throw std::runtime_error("Could not finish writing comparison CSV.");
            std::cout << "\nComparison CSV: " << argv[1] << '\n';
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
