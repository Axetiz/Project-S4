// Apsilume: Own bodies/IDs and advance one outer dt by subdividing it into synchronized numerical substeps.
// Module relationships and invariants: docs/architecture.md.
// Apsilume - Simulator implementation
#include "simulator.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace orbitsimlite {
namespace {
bool finite(const Vec3 &value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}
bool finite_state(const std::vector<Body> &bodies) {
    return std::all_of(bodies.begin(), bodies.end(), [](const Body &body) {
        return std::isfinite(body.mass) && body.mass > 0 && finite(body.pos) && finite(body.vel) &&
               finite(body.acc);
    });
}
bool positive(double value) {
    return std::isfinite(value) && value > 0;
}
} // namespace

bool AdaptiveSettings::operator==(const AdaptiveSettings &other) const {
    return relative_tolerance == other.relative_tolerance && position_tolerance == other.position_tolerance &&
           velocity_tolerance == other.velocity_tolerance && minimum_step == other.minimum_step &&
           maximum_step == other.maximum_step && maximum_attempts == other.maximum_attempts;
}

Simulator::Simulator(double G, double dt, Integrator integrator)
    : G_(G), dt_(dt), integrator_(integrator), substeps_(1), time_(0.0) {}

void Simulator::add_body(const Body &b) {
    Body copy = b;
    if (copy.id == 0 || index_of(copy.id))
        copy.id = next_id_++;
    next_id_ = std::max(next_id_, copy.id + 1);
    bodies_.push_back(copy);
    reset_diagnostics();
}

void Simulator::set_bodies(const std::vector<Body> &bs) {
    // The argument may alias get_bodies(); copy it before clearing the owned vector.
    const auto copy = bs;
    bodies_.clear();
    // Reserve explicit IDs before assigning missing ones, regardless of body order.
    reset_diagnostics();
    for (const auto &body : copy)
        next_id_ = std::max(next_id_, body.id + 1);
    for (const auto &body : copy)
        add_body(body);
}
std::optional<std::size_t> Simulator::index_of(BodyId id) const {
    for (std::size_t i = 0; i < bodies_.size(); ++i)
        if (bodies_[i].id == id)
            return i;
    return {};
}

void Simulator::clear() {
    bodies_.clear();
    reset_diagnostics();
}

void Simulator::set_dt(double timestep) {
    dt_ = timestep;
    statistics_ = {};
}
double Simulator::get_dt() const {
    return dt_;
}

void Simulator::set_integrator(Integrator i) {
    integrator_ = i;
    reset_diagnostics();
}
Integrator Simulator::get_integrator() const {
    return integrator_;
}

void Simulator::set_gravity(double gravity) {
    G_ = gravity;
    reset_diagnostics();
}
double Simulator::get_gravity() const {
    return G_;
}

void Simulator::step() {
    statistics_ = {};
    try {
        if (!positive(dt_) || !std::isfinite(G_) || G_ < 0 || !finite_state(bodies_) ||
            !std::isfinite(time_ + dt_) || time_ + dt_ == time_)
            throw std::runtime_error("Invalid numerical state or timestep; the step was not committed.");
        if (!reference_)
            reference_ = measure();
        auto candidate = bodies_;
        const int count = std::max(1, substeps_);
        const double interval = dt_ / count;
        if (!positive(interval))
            throw std::runtime_error("Numerical substep is too small to represent.");
        for (int substep = 0; substep < count; ++substep) {
            if (integrator_ == Integrator::AdaptiveRK4)
                adaptive_step(candidate, interval);
            else {
                switch (integrator_) {
                case Integrator::Euler:
                    Physics::step_euler_system(candidate, G_, interval);
                    break;
                case Integrator::RK4:
                    Physics::step_rk4_system(candidate, G_, interval);
                    break;
                case Integrator::Verlet:
                    Physics::step_verlet_system(candidate, G_, interval);
                    break;
                default:
                    throw std::runtime_error("Unknown numerical integration method.");
                }
                ++statistics_.accepted;
                statistics_.smallest_step = interval;
                statistics_.largest_step = interval;
            }
            if (!finite_state(candidate))
                throw std::runtime_error(
                    "Non-finite calculation; reduce dt or revise the initial conditions.");
        }
        bodies_ = std::move(candidate);
        time_ += dt_;
        diagnostic_cache_.reset();
    } catch (const std::exception &error) {
        statistics_.error = error.what();
        throw;
    }
}

void Simulator::set_adaptive_settings(const AdaptiveSettings &settings) {
    if (!positive(settings.relative_tolerance) || settings.relative_tolerance > 1 ||
        !positive(settings.position_tolerance) || !positive(settings.velocity_tolerance) ||
        !positive(settings.minimum_step) || !positive(settings.maximum_step) ||
        settings.minimum_step > settings.maximum_step || settings.maximum_attempts < 1 ||
        settings.maximum_attempts > 100000)
        throw std::invalid_argument("Use positive finite tolerances, 0 < relative tolerance <= 1, "
                                    "0 < minimum step <= maximum step, and 1..100000 attempts.");
    adaptive_ = settings;
    statistics_ = {};
}

const AdaptiveSettings &Simulator::get_adaptive_settings() const {
    return adaptive_;
}
const StepStatistics &Simulator::step_statistics() const {
    return statistics_;
}

void Simulator::adaptive_step(std::vector<Body> &state, double interval) {
    double elapsed = 0;
    double trial = std::min(interval, adaptive_.maximum_step);
    while (elapsed < interval) {
        if (statistics_.accepted + statistics_.rejected >= adaptive_.maximum_attempts)
            throw std::runtime_error(
                "Adaptive attempt limit reached. Reduce dt, loosen tolerances, or raise the limit.");
        trial = std::min(trial, interval - elapsed);
        if (elapsed + trial == elapsed || trial * .5 == 0)
            throw std::runtime_error("Adaptive step cannot advance at floating-point precision.");
        auto coarse = state, fine = state;
        Physics::step_rk4_system(coarse, G_, trial);
        Physics::step_rk4_system(fine, G_, trial * .5);
        Physics::step_rk4_system(fine, G_, trial * .5);
        double ratio = 0;
        if (!finite_state(coarse) || !finite_state(fine))
            ratio = std::numeric_limits<double>::infinity();
        else
            for (std::size_t index = 0; index < state.size(); ++index) {
                const auto compare = [&](const Vec3 &initial, const Vec3 &full, const Vec3 &half,
                                         double absolute) {
                    const double initial_values[] = {initial.x, initial.y, initial.z};
                    const double full_values[] = {full.x, full.y, full.z};
                    const double half_values[] = {half.x, half.y, half.z};
                    for (int axis = 0; axis < 3; ++axis) {
                        const double scale =
                            absolute + adaptive_.relative_tolerance * std::max(std::abs(initial_values[axis]),
                                                                               std::abs(half_values[axis]));
                        const double error = std::abs(half_values[axis] - full_values[axis]) / 15 / scale;
                        ratio = std::max(
                            ratio, std::isfinite(error) ? error : std::numeric_limits<double>::infinity());
                    }
                };
                compare(state[index].pos, coarse[index].pos, fine[index].pos, adaptive_.position_tolerance);
                compare(state[index].vel, coarse[index].vel, fine[index].vel, adaptive_.velocity_tolerance);
            }
        const double factor = ratio == 0 ? 4 : std::clamp(.9 * std::pow(ratio, -.2), .1, 4.0);
        if (ratio <= 1) {
            state = std::move(fine);
            ++statistics_.accepted;
            statistics_.maximum_error_ratio = std::max(statistics_.maximum_error_ratio, ratio);
            statistics_.smallest_step =
                statistics_.smallest_step == 0 ? trial : std::min(statistics_.smallest_step, trial);
            statistics_.largest_step = std::max(statistics_.largest_step, trial);
            elapsed = trial == interval - elapsed ? interval : elapsed + trial;
            trial = std::clamp(trial * factor, adaptive_.minimum_step, adaptive_.maximum_step);
        } else {
            ++statistics_.rejected;
            if (trial <= adaptive_.minimum_step)
                throw std::runtime_error("Adaptive minimum step reached before meeting tolerance. Lower the "
                                         "minimum or revise tolerances.");
            trial = std::max(adaptive_.minimum_step, trial * std::min(.9, factor));
        }
    }
}

ConservationDiagnostics Simulator::measure() const {
    ConservationDiagnostics result;
    long double energy = 0;
    long double energy_scale = 0;
    for (std::size_t first = 0; first < bodies_.size(); ++first) {
        const auto &body = bodies_[first];
        const long double kinetic = .5L * body.mass * body.vel.length_squared();
        energy += kinetic;
        energy_scale += kinetic;
        result.momentum += body.vel * body.mass;
        result.angular_momentum += Vec3::cross(body.pos, body.vel) * body.mass;
        for (std::size_t second = first + 1; second < bodies_.size(); ++second) {
            const double squared = (bodies_[second].pos - body.pos).length_squared();
            if (squared <= Physics::MinimumSeparationSquared) {
                result.valid = false;
                continue;
            }
            const long double potential =
                static_cast<long double>(G_) * body.mass * bodies_[second].mass / std::sqrt(squared);
            energy -= potential;
            energy_scale += potential;
        }
    }
    result.energy = static_cast<double>(energy);
    result.energy_scale = static_cast<double>(energy_scale);
    result.valid = result.valid && std::isfinite(result.energy) && finite(result.momentum) &&
                   finite(result.angular_momentum);
    return result;
}

ConservationReport Simulator::conservation() const {
    if (!diagnostic_cache_)
        diagnostic_cache_ = measure();
    if (!reference_)
        reference_ = diagnostic_cache_;
    ConservationReport report;
    report.current = *diagnostic_cache_;
    report.energy_change = report.current.energy - reference_->energy;
    report.momentum_change = (report.current.momentum - reference_->momentum).length();
    report.angular_momentum_change =
        (report.current.angular_momentum - reference_->angular_momentum).length();
    if (report.current.valid && reference_->valid &&
        std::abs(reference_->energy) >
            std::max(std::numeric_limits<double>::min(),
                     reference_->energy_scale * 64 * std::numeric_limits<double>::epsilon()))
        report.relative_energy_change = std::abs(report.energy_change) / std::abs(reference_->energy);
    return report;
}

void Simulator::reset_diagnostics() {
    reference_.reset();
    diagnostic_cache_.reset();
    statistics_ = {};
}

const std::vector<Body> &Simulator::get_bodies() const {
    return bodies_;
}
std::vector<Body> &Simulator::access_bodies() {
    diagnostic_cache_.reset();
    return bodies_;
}

void Simulator::set_substeps(int n) {
    substeps_ = (n > 0) ? n : 1;
}
int Simulator::get_substeps() const {
    return substeps_;
}

double Simulator::get_time() const {
    return time_;
}
void Simulator::reset_time() {
    time_ = 0.0;
    reset_diagnostics();
}

} // namespace orbitsimlite
