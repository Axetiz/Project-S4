#include "editor_controller.hpp"
#include "scene_serializer.hpp"
#include "snapshot_exporter.hpp"
#include "trajectory_prediction.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>

using namespace orbitsimlite;

namespace {
void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}

Simulator binary(Integrator method, double timestep) {
    Simulator simulation(1, timestep, method);
    simulation.add_body(Body(1, {-1, 0}, {0, -.5}, 1, 0xFFFFFF, false, false, "Left"));
    simulation.add_body(Body(1, {1, 0}, {0, .5}, 1, 0xFFFFFF, false, false, "Right"));
    return simulation;
}

double binary_error(Integrator method, double timestep) {
    auto simulation = binary(method, timestep);
    const int count = int(std::round(2 / timestep));
    for (int step = 0; step < count; ++step)
        simulation.step();
    return Vec3::distance(simulation.get_bodies()[1].pos, {std::cos(1.0), std::sin(1.0)});
}

void convergence() {
    for (auto method : {Integrator::Euler, Integrator::RK4, Integrator::Verlet}) {
        const double coarse = binary_error(method, .1), fine = binary_error(method, .05);
        const double ratio = coarse / fine;
        std::cout << integrator_name(method) << " convergence ratio: " << ratio << '\n';
        require(fine < coarse, "Refinement did not reduce orbit error");
        if (method == Integrator::Euler)
            require(ratio > 1.7 && ratio < 2.3, "Euler first-order convergence failed");
        if (method == Integrator::Verlet)
            require(ratio > 3.5 && ratio < 4.5, "Verlet second-order convergence failed");
        if (method == Integrator::RK4)
            require(ratio > 12 && ratio < 20, "RK4 fourth-order convergence failed");
    }
}

void final_forces_and_conservation() {
    for (auto method : {Integrator::Euler, Integrator::RK4, Integrator::Verlet, Integrator::AdaptiveRK4}) {
        auto simulation = binary(method, .01);
        const auto initial = simulation.conservation();
        require(initial.current.valid && std::abs(initial.current.energy + .25) < 1e-14,
                "Circular binary energy reference is wrong");
        for (int step = 0; step < 1000; ++step)
            simulation.step();
        const auto report = simulation.conservation();
        require(report.current.valid && report.relative_energy_change.has_value(),
                "Valid diagnostics unavailable");
        require(report.momentum_change < 1e-12 && report.angular_momentum_change < 1e-10,
                "Isolated binary conservation regressed");
        if (method == Integrator::Verlet)
            require(*report.relative_energy_change < 1e-7, "Verlet energy drift excessive");
        for (const auto &body : simulation.get_bodies())
            require((body.acc - Physics::acceleration(body, simulation.get_bodies(), 1)).length() < 1e-12,
                    "Final-state acceleration differs between force paths");
        require(simulation.get_bodies()[1].name == "Right" && simulation.get_bodies()[1].id == 2,
                "Integration lost body metadata");
    }
}

void verlet_reversibility_and_substeps() {
    auto forward = binary(Integrator::Verlet, .01);
    const auto initial = forward.get_bodies();
    for (int step = 0; step < 100; ++step)
        forward.step();
    auto &bodies = forward.access_bodies();
    for (auto &body : bodies)
        body.vel = -body.vel;
    for (int step = 0; step < 100; ++step)
        forward.step();
    for (std::size_t index = 0; index < initial.size(); ++index)
        require((forward.get_bodies()[index].pos - initial[index].pos).length() < 1e-12,
                "Verlet time reversal failed");
    for (auto method : {Integrator::Euler, Integrator::RK4, Integrator::Verlet}) {
        auto divided = binary(method, .1), reference = binary(method, .01);
        divided.set_substeps(10);
        divided.step();
        for (int step = 0; step < 10; ++step)
            reference.step();
        require((divided.get_bodies()[1].pos - reference.get_bodies()[1].pos).length() < 1e-14,
                "Substeps do not reuse the same integration path");
    }
}

void adaptive_accuracy_and_bounds() {
    double loose_error = 0;
    for (double tolerance : {1e-3, 1e-10}) {
        auto simulation = binary(Integrator::AdaptiveRK4, 2);
        auto settings = simulation.get_adaptive_settings();
        settings.relative_tolerance = tolerance;
        settings.position_tolerance = tolerance * .01;
        settings.velocity_tolerance = tolerance * .01;
        simulation.set_adaptive_settings(settings);
        simulation.step();
        const auto &statistics = simulation.step_statistics();
        const double error = Vec3::distance(simulation.get_bodies()[1].pos, {std::cos(1.0), std::sin(1.0)});
        std::cout << "Adaptive tolerance " << tolerance << ": position error " << error << ", accepted "
                  << statistics.accepted << ", rejected " << statistics.rejected << '\n';
        require(simulation.get_time() == 2 && statistics.accepted > 0 && statistics.maximum_error_ratio <= 1,
                "Adaptive step did not cover outer dt with accepted local errors");
        if (tolerance == 1e-3)
            loose_error = error;
        else
            require(error < loose_error / 100 && error < 1e-7 && statistics.rejected > 0,
                    "Tighter adaptive tolerance did not improve accuracy");
    }
    auto capped = binary(Integrator::AdaptiveRK4, .2);
    auto settings = capped.get_adaptive_settings();
    settings.maximum_step = .03;
    capped.set_adaptive_settings(settings);
    capped.set_substeps(2);
    capped.step();
    require(capped.step_statistics().largest_step <= .03 && std::abs(capped.get_time() - .2) < 1e-15,
            "Adaptive maximum step or outer time was not respected");
}

void transactional_failures() {
    for (bool minimum_failure : {false, true}) {
        auto simulation = binary(Integrator::AdaptiveRK4, 1);
        auto settings = simulation.get_adaptive_settings();
        if (minimum_failure) {
            settings.relative_tolerance = 1e-14;
            settings.position_tolerance = settings.velocity_tolerance = 1e-16;
            settings.minimum_step = settings.maximum_step = 1;
        } else {
            settings.maximum_step = .01;
            settings.maximum_attempts = 1;
        }
        simulation.set_adaptive_settings(settings);
        const auto original = simulation.get_bodies();
        bool failed = false;
        try {
            simulation.step();
        } catch (const std::runtime_error &) {
            failed = true;
        }
        require(failed && simulation.get_time() == 0 && !simulation.step_statistics().error.empty(),
                "Adaptive limit did not report a transactional failure");
        for (std::size_t index = 0; index < original.size(); ++index)
            require((simulation.get_bodies()[index].pos - original[index].pos).length() == 0 &&
                        (simulation.get_bodies()[index].vel - original[index].vel).length() == 0,
                    "Failed step partially mutated the live state");
    }
    SceneDocument document;
    document.simulation = binary(Integrator::AdaptiveRK4, 1);
    auto settings = document.simulation.get_adaptive_settings();
    settings.maximum_step = .01;
    settings.maximum_attempts = 1;
    document.simulation.set_adaptive_settings(settings);
    SimulationController controller;
    controller.configure(document);
    controller.single_step(document);
    require(controller.paused && !controller.numerical_error.empty() && document.simulation.get_time() == 0,
            "User-facing step failure did not pause safely");
    settings.maximum_attempts = 4096;
    document.simulation.set_adaptive_settings(settings);
    controller.single_step(document);
    require(controller.numerical_error.empty() && document.simulation.get_time() == 1,
            "Correcting settings did not recover from numerical failure");
    auto overflow = binary(Integrator::RK4, 1);
    overflow.access_bodies()[0].vel.x = std::numeric_limits<double>::max();
    bool failed = false;
    try {
        overflow.step();
    } catch (const std::runtime_error &) {
        failed = true;
    }
    require(failed && overflow.get_time() == 0, "Non-finite fixed-step result was committed");
}

void persistence_and_validation() {
    ScenarioPreset scene;
    scene.name = "Numerical options";
    scene.gravity = 1;
    scene.adaptive.relative_tolerance = 2e-9;
    scene.adaptive.position_tolerance = 3e-11;
    scene.adaptive.velocity_tolerance = 4e-12;
    scene.adaptive.minimum_step = 1e-8;
    scene.adaptive.maximum_step = .2;
    scene.adaptive.maximum_attempts = 1234;
    for (auto method : {Integrator::Euler, Integrator::RK4, Integrator::Verlet, Integrator::AdaptiveRK4}) {
        scene.integrator = method;
        std::string encoded;
        require(bool(SceneSerializer::encode(scene, encoded)), "New method failed to save");
        ScenarioPreset decoded;
        require(bool(SceneSerializer::decode(encoded, decoded)) && decoded.integrator == method &&
                    decoded.adaptive == scene.adaptive,
                "Numerical settings failed to round-trip");
        SceneDocument document;
        document.apply(decoded);
        require(document.snapshot().adaptive == scene.adaptive, "Document dropped numerical settings");
        auto invalid = nlohmann::json::parse(encoded);
        invalid["adaptive"]["maximum_attempts"] = 1.5;
        require(!SceneSerializer::decode(invalid.dump(), decoded) && decoded.adaptive == scene.adaptive,
                "Invalid load was not transactional");
        for (int version : {1, 2}) {
            auto legacy = nlohmann::json::parse(encoded);
            legacy["schema_version"] = version;
            legacy["integrator"] = "RK4";
            legacy.erase("adaptive");
            require(bool(SceneSerializer::decode(legacy.dump(), decoded)) &&
                        decoded.adaptive == AdaptiveSettings{},
                    "Legacy scene defaults were not preserved");
        }
    }
    SceneDocument document;
    document.apply(scene);
    document.selection.reset();
    EditorController editor;
    require(editor.set_property(document, Property::RelativeTolerance, "1e-9").empty(),
            "Global tolerance incorrectly requires a selected body");
    const auto original = document.simulation.get_adaptive_settings();
    for (const auto *invalid : {"0", "-1", "nan", "2"})
        require(!editor.set_property(document, Property::RelativeTolerance, invalid).empty() &&
                    document.simulation.get_adaptive_settings() == original,
                "Invalid tolerance was committed");
    require(!editor.set_property(document, Property::MinimumStep, "1").empty(),
            "Inverted step bounds accepted");
    require(!editor.set_property(document, Property::MaximumAttempts, "2.5").empty(),
            "Fractional attempt limit accepted");
}

void diagnostic_references() {
    SceneDocument document;
    document.simulation = binary(Integrator::Euler, .2);
    document.simulation.conservation();
    document.simulation.step();
    require(std::abs(document.simulation.conservation().energy_change) > 1e-8, "Energy change not measured");
    document.mark_edited();
    require(document.simulation.conservation().energy_change == 0,
            "Edit did not restart diagnostics reference");
    Simulator free(0, .1, Integrator::Verlet);
    free.add_body(Body(1, {}, {}, 1, 0));
    require(!free.conservation().relative_energy_change,
            "Zero reference energy must not produce a relative drift");
    free.add_body(Body(1, {}, {}, 1, 0));
    require(!free.conservation().current.valid, "Overlap cutoff must invalidate conservation interpretation");
    free.set_bodies({});
    require(free.conservation().current.valid && free.conservation().current.energy == 0,
            "Replacing bodies with an empty state retained stale diagnostics");
}

void prediction_and_playback() {
    for (auto method : {Integrator::Euler, Integrator::RK4, Integrator::Verlet, Integrator::AdaptiveRK4}) {
        SceneDocument document;
        document.simulation = Simulator(0, .01, method);
        document.simulation.add_body(Body(1, {}, {1, 2, 3}, 1, 0));
        TrajectoryPrediction prediction;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            prediction.update(document.simulation, 0, 1, 1, true);
        } while (!prediction.complete() && std::chrono::steady_clock::now() < deadline);
        require(prediction.complete() && prediction.error().empty(),
                "Shared-engine prediction did not complete");
        require((prediction.points().back() - Vec3{6, 12, 18}).length() < 1e-10 &&
                    document.simulation.get_time() == 0 &&
                    document.simulation.get_bodies()[0].pos.length() == 0,
                "Prediction diverged from free flight or mutated the live scene");
        SimulationController controller;
        controller.configure(document);
        controller.collisions = CollisionMode::Ignore;
        for (int frame = 0; frame < 60; ++frame)
            controller.advance(document, 1.0 / 60);
        require(std::abs(document.simulation.get_time() - .6) < 1e-12,
                "Integration choice changed playback scheduling");
    }
    auto simulation = binary(Integrator::AdaptiveRK4, .01);
    TrajectoryPrediction prediction;
    prediction.update(simulation, 0, 1, 1, true);
    auto settings = simulation.get_adaptive_settings();
    settings.maximum_attempts = 1;
    settings.maximum_step = 1e-6;
    simulation.set_adaptive_settings(settings);
    prediction.update(simulation, 0, 1, 1, true);
    require(!prediction.error().empty() && simulation.get_time() == 0,
            "Tolerance changes did not invalidate prediction or failure mutated the live scene");
}

void export_diagnostics() {
    const auto folder =
        std::filesystem::temp_directory_path() /
        ("apsilume-numerical-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    AppPaths paths{folder, folder / "scenes", folder / "exports"};
    std::string error;
    require(paths.ensure(error), "Could not create isolated export directory");
    SceneDocument document;
    document.simulation = binary(Integrator::AdaptiveRK4, .1);
    SimulationController controller;
    controller.configure(document);
    controller.collisions = CollisionMode::Ignore;
    controller.single_step(document);
    SnapshotExporter exporter;
    exporter.options = {true, true};
    exporter.begin(paths, "Numerical checks");
    const auto intended_json = exporter.json_path;
    exporter.json_path = folder / "occupied";
    std::filesystem::create_directory(exporter.json_path);
    std::ofstream(exporter.json_path / "keep") << "original";
    exporter.update(document, controller, 0, true);
    require(!exporter.error.empty(), "Failed export did not report an error");
    exporter.json_path = intended_json;
    exporter.update(document, controller, 0, true);
    std::ifstream input(exporter.json_path);
    const auto snapshot = nlohmann::json::parse(input);
    require(exporter.error.empty() && snapshot.at("numerics").at("integrator") == "Adaptive RK4" &&
                snapshot.at("numerics").at("last_step").at("accepted").get<int>() > 0 &&
                snapshot.at("numerics").at("conservation").at("valid").get<bool>() &&
                snapshot.at("bodies").size() == 2,
            "Exports omitted numerical diagnostics or legacy body fields");
    input.close();
    std::ifstream csv(exporter.csv_path);
    std::string header;
    std::getline(csv, header);
    require(header.find("pos_z,vel_x,vel_y,vel_z") != std::string::npos, "CSV compatibility regressed");
    csv.close();
    std::filesystem::remove_all(folder);
}

void check_headless_exports(const std::filesystem::path &folder, const std::string &method) {
    std::optional<std::filesystem::directory_entry> latest;
    for (const auto &entry : std::filesystem::directory_iterator(folder / "exports"))
        if (entry.path().extension() == ".json" &&
            (!latest || entry.last_write_time() > latest->last_write_time()))
            latest = entry;
    require(latest.has_value(), "Headless launch did not create JSON output");
    std::ifstream input(latest->path());
    const auto snapshot = nlohmann::json::parse(input);
    require(snapshot.at("body_count") == 3 && snapshot.at("bodies").size() == 3 &&
                std::abs(snapshot.at("time_seconds").get<double>() - .1) < 1e-12,
            "Headless launch produced incorrect body count or simulation time");
    const std::string expected = method == "euler"    ? "Symplectic Euler"
                                 : method == "rk4"    ? "RK4"
                                 : method == "verlet" ? "Velocity Verlet"
                                                      : "Adaptive RK4";
    require(snapshot.at("numerics").at("integrator") == expected, "CLI integrator selection was not applied");
    for (const auto &body : snapshot.at("bodies"))
        for (const auto *quantity : {"position", "velocity", "acceleration"})
            for (const auto *axis : {"x", "y", "z"})
                require(std::isfinite(body.at(quantity).at(axis).get<double>()),
                        "Non-finite CLI export component");
    auto csv_path = latest->path();
    csv_path.replace_extension(".csv");
    std::ifstream csv(csv_path);
    std::string line;
    std::getline(csv, line);
    require(line.find("pos_z,vel_x,vel_y,vel_z") != std::string::npos, "CLI CSV is missing XYZ columns");
    int rows = 0;
    while (std::getline(csv, line))
        if (!line.empty())
            ++rows;
    require(rows == 3, "CLI CSV does not contain all bodies");
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 1) {
        try {
            require(argc == 4 && std::string(argv[1]) == "--check-exports", "Unexpected test arguments");
            check_headless_exports(argv[2], argv[3]);
            std::cout << "Headless JSON/CSV workflow verified for " << argv[3] << '\n';
            return 0;
        } catch (const std::exception &error) {
            std::cerr << error.what() << '\n';
            return 1;
        }
    }
    int failures = 0;
    const auto run = [&](const char *name, auto test) {
        try {
            test();
            std::cout << "[Numerical] " << name << ": OK\n";
        } catch (const std::exception &error) {
            ++failures;
            std::cerr << "[Numerical] " << name << ": " << error.what() << '\n';
        }
    };
    run("convergence orders", convergence);
    run("shared forces and conservation", final_forces_and_conservation);
    run("Verlet reversibility and substeps", verlet_reversibility_and_substeps);
    run("adaptive accuracy and bounds", adaptive_accuracy_and_bounds);
    run("transactional failure and recovery", transactional_failures);
    run("scene compatibility and validation", persistence_and_validation);
    run("diagnostics references and unavailable cases", diagnostic_references);
    run("shared prediction and playback", prediction_and_playback);
    run("JSON diagnostics and CSV compatibility", export_diagnostics);
    return failures ? 1 : 0;
}
