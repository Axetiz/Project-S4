#pragma once
#include "scene.hpp"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace orbitsimlite {
inline nlohmann::json adaptive_json(const AdaptiveSettings &settings) {
    return {{"relative_tolerance", settings.relative_tolerance},
            {"position_tolerance", settings.position_tolerance},
            {"velocity_tolerance", settings.velocity_tolerance},
            {"minimum_step", settings.minimum_step},
            {"maximum_step", settings.maximum_step},
            {"maximum_attempts", settings.maximum_attempts}};
}

inline AdaptiveSettings read_adaptive(const nlohmann::json &value) {
    AdaptiveSettings settings;
    settings.relative_tolerance = value.at("relative_tolerance").get<double>();
    settings.position_tolerance = value.at("position_tolerance").get<double>();
    settings.velocity_tolerance = value.at("velocity_tolerance").get<double>();
    settings.minimum_step = value.at("minimum_step").get<double>();
    settings.maximum_step = value.at("maximum_step").get<double>();
    const auto &attempts = value.at("maximum_attempts");
    if (!attempts.is_number_integer() || attempts.get<double>() < 1 || attempts.get<double>() > 100000)
        throw std::invalid_argument("Adaptive attempts must be a whole number between 1 and 100000.");
    settings.maximum_attempts = attempts.get<int>();
    Simulator validator;
    validator.set_adaptive_settings(settings);
    return settings;
}

inline nlohmann::json numerical_json(const Simulator &simulation) {
    const auto diagnostics = simulation.conservation();
    const auto &statistics = simulation.step_statistics();
    const auto vector = [](const Vec3 &value) {
        return nlohmann::json{{"x", value.x}, {"y", value.y}, {"z", value.z}};
    };
    return {{"integrator", integrator_name(simulation.get_integrator())},
            {"dt", simulation.get_dt()},
            {"substeps", simulation.get_substeps()},
            {"adaptive", adaptive_json(simulation.get_adaptive_settings())},
            {"last_step",
             {{"accepted", statistics.accepted},
              {"rejected", statistics.rejected},
              {"minimum_step", statistics.smallest_step},
              {"maximum_step", statistics.largest_step},
              {"accepted_error_ratio", statistics.maximum_error_ratio},
              {"error", statistics.error}}},
            {"conservation",
             {{"valid", diagnostics.current.valid},
              {"energy", diagnostics.current.energy},
              {"energy_change", diagnostics.energy_change},
              {"relative_energy_change", diagnostics.relative_energy_change
                                             ? nlohmann::json(*diagnostics.relative_energy_change)
                                             : nlohmann::json(nullptr)},
              {"momentum", vector(diagnostics.current.momentum)},
              {"angular_momentum", vector(diagnostics.current.angular_momentum)},
              {"momentum_change", diagnostics.momentum_change},
              {"angular_momentum_change", diagnostics.angular_momentum_change}}}};
}
} // namespace orbitsimlite
