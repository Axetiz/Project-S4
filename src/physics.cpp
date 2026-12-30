// Apsilume: Newtonian acceleration and numerical integrators. System RK4 advances every interacting source at
// every stage. Module relationships and invariants: docs/architecture.md. Apsilume - Physics implementation
//
// The routines in this file implement:
//  - Newtonian gravitational acceleration between point masses
//  - a symplectic Euler integrator
//  - coupled RK4 for N-body systems and a fixed-field single-body RK4 helper
//
// Values are doubles in one consistent unit system: SI or a dimensionless scene such as G=1.
#include "physics.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace orbitsimlite {
namespace {
Vec3 interaction(const Vec3 &delta, double gravity) {
    const double squared = delta.length_squared();
    if (squared <= Physics::MinimumSeparationSquared)
        return {};
    const double inverse = 1 / std::sqrt(squared);
    return delta * (gravity * inverse * inverse * inverse);
}
void accumulate(Vec3 &sum, Vec3 &correction, const Vec3 &value) {
    const Vec3 adjusted = value - correction;
    const Vec3 next = sum + adjusted;
    correction = (next - sum) - adjusted;
    sum = next;
}
std::vector<Vec3> positions_of(const std::vector<Body> &bodies) {
    std::vector<Vec3> positions;
    positions.reserve(bodies.size());
    for (const auto &body : bodies)
        positions.push_back(body.pos);
    return positions;
}
} // namespace

Vec3 Physics::acceleration(const Body &target, const std::vector<Body> &others, double G) {
    Vec3 acc{}, correction{};
    for (const auto &o : others) {
        // Skip exact same position to avoid singularity; also covers the case
        // where 'target' might accidentally be present in 'others'.
        // a = G * m / r^2 * r_hat = G * m * r / |r|^3
        accumulate(acc, correction, interaction(o.pos - target.pos, G) * o.mass);
    }
    return acc;
}

std::vector<Vec3> Physics::accelerations(const std::vector<Body> &bodies, const std::vector<Vec3> &positions,
                                         double G) {
    if (positions.size() != bodies.size())
        throw std::invalid_argument("Force evaluation requires one position per body.");
    std::vector<Vec3> output(bodies.size()), correction(bodies.size());
    for (std::size_t first = 0; first < bodies.size(); ++first)
        for (std::size_t second = first + 1; second < bodies.size(); ++second) {
            const Vec3 pair = interaction(positions[second] - positions[first], G);
            accumulate(output[first], correction[first], pair * bodies[second].mass);
            accumulate(output[second], correction[second], -pair * bodies[first].mass);
        }
    return output;
}

void Physics::refresh_accelerations(std::vector<Body> &bodies, double G) {
    const auto values = accelerations(bodies, positions_of(bodies), G);
    for (std::size_t index = 0; index < bodies.size(); ++index)
        bodies[index].acc = values[index];
}

void Physics::step_euler_system(std::vector<Body> &bodies, double G, double dt) {
    const auto values = accelerations(bodies, positions_of(bodies), G);
    for (std::size_t index = 0; index < bodies.size(); ++index)
        step_euler(bodies[index], values[index], dt);
    refresh_accelerations(bodies, G);
}

void Physics::step_verlet_system(std::vector<Body> &bodies, double G, double dt) {
    refresh_accelerations(bodies, G);
    for (auto &body : bodies) {
        body.vel += body.acc * (dt * .5);
        body.pos += body.vel * dt;
    }
    refresh_accelerations(bodies, G);
    for (auto &body : bodies)
        body.vel += body.acc * (dt * .5);
}

void Physics::step_euler(Body &body, const Vec3 &acc, double dt) {
    body.acc = acc;
    // Symplectic Euler: update velocity using current acceleration, then
    // update position using the new velocity.
    body.vel += body.acc * dt;
    body.pos += body.vel * dt;
}

void Physics::step_rk4(Body &body, const std::vector<Body> &others, double G, double dt) {
    // Educational RK4 using 'others' at their current positions.
    //
    // We treat the velocity v and position x of a single body as the state
    // and integrate according to:
    //   x' = v
    //   v' = a(x),  where a(x) is computed from Newtonian gravity.
    //
    // For a concise derivation and stability discussion see:
    //   https://en.wikipedia.org/wiki/Runge%E2%80%93Kutta_methods
    auto acc_at = [&](const Vec3 &pos) {
        Body temp = body;
        temp.pos = pos;
        return Physics::acceleration(temp, others, G);
    };

    const Vec3 x0 = body.pos;
    const Vec3 v0 = body.vel;

    const Vec3 k1_v = acc_at(x0);
    const Vec3 k1_x = v0;

    const Vec3 k2_v = acc_at(x0 + 0.5 * dt * k1_x);
    const Vec3 k2_x = v0 + 0.5 * dt * k1_v;

    const Vec3 k3_v = acc_at(x0 + 0.5 * dt * k2_x);
    const Vec3 k3_x = v0 + 0.5 * dt * k2_v;

    const Vec3 k4_v = acc_at(x0 + dt * k3_x);
    const Vec3 k4_x = v0 + dt * k3_v;

    body.vel = v0 + (dt / 6.0) * (k1_v + 2.0 * k2_v + 2.0 * k3_v + k4_v);
    body.pos = x0 + (dt / 6.0) * (k1_x + 2.0 * k2_x + 2.0 * k3_x + k4_x);
    body.acc = acc_at(body.pos);
}

void Physics::step_rk4_system(std::vector<Body> &bodies, double G, double dt) {
    const std::size_t count = bodies.size();
    if (count == 0)
        return;
    // State is (position, velocity): dx/dt = velocity and dv/dt = joint gravitational acceleration.
    // Each array holds all bodies at one RK4 stage, avoiding frozen-source approximations.
    std::array<std::vector<Vec3>, 4> position_derivative, velocity_derivative;
    for (int stage = 0; stage < 4; ++stage) {
        position_derivative[stage].resize(count);
        velocity_derivative[stage].resize(count);
    }
    std::vector<Vec3> positions(count);
    // Evaluate each pair once. Both members receive the same interaction at
    // the same stage, preserving Newton's action/reaction symmetry.
    const auto evaluate = [&](std::vector<Vec3> &output) { output = accelerations(bodies, positions, G); };
    for (std::size_t i = 0; i < count; ++i) {
        positions[i] = bodies[i].pos;
        position_derivative[0][i] = bodies[i].vel;
    }
    evaluate(velocity_derivative[0]);
    // Stage offsets are dt/2, dt/2 and dt, all measured from the original state.
    for (int stage = 1; stage < 4; ++stage) {
        const double interval = stage == 3 ? dt : dt * 0.5;
        for (std::size_t i = 0; i < count; ++i) {
            positions[i] = bodies[i].pos + position_derivative[stage - 1][i] * interval;
            position_derivative[stage][i] = bodies[i].vel + velocity_derivative[stage - 1][i] * interval;
        }
        evaluate(velocity_derivative[stage]);
    }
    for (std::size_t i = 0; i < count; ++i) {
        bodies[i].pos += (position_derivative[0][i] + 2 * position_derivative[1][i] +
                          2 * position_derivative[2][i] + position_derivative[3][i]) *
                         (dt / 6);
        bodies[i].vel += (velocity_derivative[0][i] + 2 * velocity_derivative[1][i] +
                          2 * velocity_derivative[2][i] + velocity_derivative[3][i]) *
                         (dt / 6);
        positions[i] = bodies[i].pos;
    }
    // Store acceleration at the final joint state for display/export, not the fourth trial state.
    evaluate(velocity_derivative[0]);
    for (std::size_t i = 0; i < count; ++i)
        bodies[i].acc = velocity_derivative[0][i];
}

} // namespace orbitsimlite
