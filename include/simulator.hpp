// Apsilume - Simulator
//
// The Simulator owns the collection of bodies and is responsible for:
//  - storing global simulation parameters (G, dt, integrator, substeps)
//  - advancing the system in time via Physics integrators
//  - exposing read/write access to the current bodies
//
// It deliberately stays agnostic of any rendering or input concerns.
// Interactive/file validation belongs to EditorController/SceneSerializer; direct
// numerical clients are responsible for providing meaningful finite parameters.
#pragma once

#include "body.hpp"
#include "physics.hpp"
#include <optional>
#include <string>
#include <vector>

namespace orbitsimlite {

enum class Integrator { Euler, RK4, Verlet, AdaptiveRK4 };

struct AdaptiveSettings {
    double relative_tolerance{1e-8};
    double position_tolerance{1e-10};
    double velocity_tolerance{1e-10};
    double minimum_step{1e-12};
    double maximum_step{1e100};
    int maximum_attempts{4096};
    bool operator==(const AdaptiveSettings &other) const;
    bool operator!=(const AdaptiveSettings &other) const { return !(*this == other); }
};

struct StepStatistics {
    int accepted{0}, rejected{0};
    double smallest_step{0}, largest_step{0}, maximum_error_ratio{0};
    std::string error;
};

struct ConservationDiagnostics {
    double energy{0};
    double energy_scale{0};
    Vec3 momentum{}, angular_momentum{};
    bool valid{true};
};

struct ConservationReport {
    ConservationDiagnostics current;
    double energy_change{0}, momentum_change{0}, angular_momentum_change{0};
    std::optional<double> relative_energy_change;
};

class Simulator {
  public:
    // Construct a simulator with given gravitational constant G (in SI units),
    // base timestep dt (seconds) and integrator type. The actual internal step
    // can be further refined using 'set_substeps'.
    explicit Simulator(double G = Physics::DefaultG, double dt = 1.0,
                       Integrator integrator = Integrator::RK4);

    // Body management -------------------------------------------------------

    // Append a copy, assigning a fresh ID if it is absent or already in use.
    void add_body(const Body &b);

    // Replace bodies while reserving explicit IDs before allocating missing ones.
    void set_bodies(const std::vector<Body> &bs);

    // Remove all bodies.
    void clear();

    std::optional<std::size_t> index_of(BodyId id) const;

    // Time step (seconds) ---------------------------------------------------

    void set_dt(double timestep);
    double get_dt() const;

    // Choose the integration scheme used in 'step()'.
    void set_integrator(Integrator i);
    Integrator get_integrator() const;
    void set_adaptive_settings(const AdaptiveSettings &settings);
    const AdaptiveSettings &get_adaptive_settings() const;
    const StepStatistics &step_statistics() const;
    ConservationReport conservation() const;
    void reset_diagnostics();

    // Gravitational constant (SI units) ------------------------------------

    void set_gravity(double gravity);
    double get_gravity() const;

    // Substepping -----------------------------------------------------------
    //
    // Each call to 'step()' advances the simulation by dt_. Internally this
    // can be subdivided into 'n' smaller steps of size dt_/n to improve
    // stability for tight orbits (e.g., Earth–Moon) without changing the
    // externally visible timestep.
    void set_substeps(int n);
    int get_substeps() const;

    // Simulation time -------------------------------------------------------

    // Return the accumulated simulation time in seconds since construction
    // or the last call to 'reset_time()'.
    double get_time() const;

    // Reset the accumulated simulation time to zero. Does not modify bodies.
    void reset_time();

    // Advance the whole system by one external step of size dt_. Depending
    // on the configured substeps, this may internally perform multiple
    // smaller integration steps.
    void step();

    // Access the current bodies. The non-const accessor is intended for
    // editing and collision controllers. Drawing uses the const view.
    // External users should prefer the const view where possible.
    const std::vector<Body> &get_bodies() const;
    std::vector<Body> &access_bodies();

  private:
    BodyId next_id_{1};
    double G_;
    double dt_;
    Integrator integrator_;
    std::vector<Body> bodies_;
    int substeps_;
    double time_{0.0};
    AdaptiveSettings adaptive_;
    StepStatistics statistics_;
    mutable std::optional<ConservationDiagnostics> reference_, diagnostic_cache_;
    ConservationDiagnostics measure() const;
    void adaptive_step(std::vector<Body> &state, double interval);
};

} // namespace orbitsimlite
