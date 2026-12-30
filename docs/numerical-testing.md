# S4 numerical methods: implementation and visible tests

All physics, integration, diagnostics, comparison tools and correctness tests are C++17.
The optional Windows desktop driver uses PowerShell and native Windows input APIs; no Python is required.
Project-S3 is unchanged. Work and build only from Project-S4.

## Build and launch the correct version

Use a fresh build directory: the copied `build` and `build-review` caches still refer to S3.
Do not build or launch those inherited directories for S4 work.

From an environment with CMake, a C++ compiler and the graphical dependencies configured:

```sh
cmake -S . -B build-s4 -DCMAKE_BUILD_TYPE=Release
cmake --build build-s4 --config Release --parallel 4
ctest --test-dir build-s4 --build-config Release --output-on-failure
```

On this Windows computer, the native Ninja executable is `build-s4\orbit_simulator.exe`.
If configuring a fresh MSVC environment, use a developer terminal and pass the existing vcpkg
toolchain with `-DCMAKE_TOOLCHAIN_FILE=C:/Users/Valery/vcpkg/scripts/buildsystems/vcpkg.cmake`.
The shared SFML DLL directory must be on PATH, unless the DLLs are deployed beside the executable.

For a controlled graphical comparison in PowerShell:

```powershell
$env:PATH = "$env:USERPROFILE\vcpkg\installed\x64-windows\bin;$env:PATH"
.\build-s4\orbit_simulator.exe --run --load-scene .\examples\scenes\numerical-binary.json --data-dir .\build-s4\manual-data
```

Press Space to pause. Collapse **Bodies** and **Selected body**, then expand **Simulation & outputs**.
Scroll over the right sidebar to reach all controls and diagnostics. The method button and `I` shortcut
cycle **Symplectic Euler -> RK4 -> Velocity Verlet -> Adaptive RK4 -> Symplectic Euler**.
Old methods and shortcuts are retained. The initially selected method remains RK4 unless overridden.

## 1. Numerical baseline and convergence

**Implementation:** analytic circular-binary comparisons and regression tests for first-order Euler,
second-order Verlet and fourth-order RK4, plus conservation and spatial-rotation checks.

**Visible test:**

```powershell
.\build-s4\compare_integrators.exe .\build-s4\comparison.csv
```

The console prints one table for all four methods, and the CSV can be opened in a spreadsheet.
Every row starts from the same equal-mass circular binary and ends at simulation time 2.
The exact right-body position is `(cos(1), sin(1), 0)`, with initial energy -0.25.
Compare **position error**, **energy drift**, accepted/rejected internal intervals and runtime.

**Expected:** halving dt reduces the fixed-method position error by approximately 2, 4 and 16 for
Euler, Verlet and RK4 respectively in this smooth reference case. Adaptive behavior is tolerance-driven;
do not assign it a convergence order from this outer-dt table. Runtime is a single local observation,
not a rigorous performance ranking. Smaller energy drift alone does not prove a more accurate trajectory.

## 2. Shared force evaluation and final accelerations

**Implementation:** all system integrators use `Physics::accelerations`, which evaluates each pair once
with matching source-stage positions and compensated vector accumulation. The field/single-target helper
uses the same interaction kernel. RK4 remains fully coupled. Euler now also publishes acceleration at
the final state rather than retaining its pre-step acceleration.

**Visible test:** select each method, press **Step**, and inspect the body acceleration arrows (`V`).
Enable live JSON output and inspect each body's `acceleration` alongside its `position`.
They should remain finite for the supplied binary scene. All methods should retain the same body names,
IDs and display properties.

**Automated proof:** the numerical suite checks each method's final acceleration against an independent
single-target evaluation of the final joint state, and checks that substeps reuse the same stepping path.
Refactoring itself is not a new visual effect; its externally visible benefit is consistent results across callers.

## 3. Velocity Verlet without removing Euler or RK4

**Implementation:** synchronized half-velocity kick, full-position drift, force refresh and second half-kick.
This method is appropriate for the current position-dependent Newtonian force. It is second order and
symplectic with fixed internal steps; its advantages are not a promise that it always beats RK4.

**Visible test:**
1. Open the comparison scene, pause, select **Velocity Verlet**, and set dt to `0.2`, substeps to `1`.
2. Use **Step** repeatedly. Inspect energy drift and angular-momentum change in the simulation section.
3. Restart from the same scene and repeat with dt `0.1` and the same simulated duration, not the same step count.
4. Use the comparison executable for an exact equal-duration, analytic-error comparison.
5. Press `I` repeatedly: Euler and RK4 must still be available and usable.

**Expected:** the reference orbit remains bounded at these settings and position error decreases under
refinement. Do not use a method switch halfway through a run as a fair comparison of complete trajectories.
The test suite also checks time reversibility by reversing velocities and integrating back.

## 4. Adaptive RK4 with explicit limits

**Implementation:** compare one full coupled RK4 step with two half-steps. For each position and velocity
component, estimate the fine solution's local error as `abs(fine - coarse) / 15` and divide by
`absolute_tolerance + relative_tolerance * max(abs(initial), abs(fine))`.
Use the largest component ratio. Accept only ratios at most 1, commit the two-half-step solution,
and adjust the next trial with a bounded safety factor and a fifth-root controller.
This is RK4 step doubling, not an embedded RK45 implementation or an exact global-error guarantee.

**Visible controls:** select **Adaptive RK4**. Six additional fields appear:
- Relative tolerance (positive and at most 1).
- Absolute position tolerance, in the scene's position units.
- Absolute velocity tolerance, in the scene's velocity units.
- Minimum internal step.
- Maximum internal step.
- Attempt limit per outer step, including accepted and rejected trials across all substeps.

The outer dt still specifies exactly how much simulation time **Step** requests. Substeps divide that
interval; adaptive trials can refine each subdivision further. The maximum internal step defaults to
an effectively unrestrictive value, but no trial exceeds its remaining subdivision. A final endpoint
fragment may be smaller than the minimum; if it fails its tolerance check, the outer step fails.

**Visible accuracy test:** reopen the binary scene, choose Adaptive RK4, set dt `2`, substeps `1`,
relative tolerance `1e-3` and both absolute tolerances `1e-5`. Press **Step** once. Repeat from the
original scene using relative tolerance `1e-10` and absolute tolerances `1e-12`.
Inspect **Last step**, **Internal h**, and **Accepted local error / tolerance**.
The tighter run should require more work and give a smaller analytic position error; inspect body
Right at time 2 against `(0.540302305868, 0.841470984808, 0)`.
Use the numeric fields or JSON, not visual smoothness, to judge that difference.

**Visible validation test:** type `-1` or `0` into relative tolerance and press Enter.
The field displays an error and the previous setting remains committed. Escape cancels the invalid edit.
Try a minimum step larger than the maximum: this must also be rejected.

**Visible safe-failure test:** reopen the binary scene, pause, choose Adaptive RK4 and set dt `1`,
substeps `1`, relative tolerance `1e-14`, both absolute tolerances `1e-16`, minimum step `1` and
maximum step `1`. Note the time and body coordinates, then press **Step**.
The status explains that the minimum step was reached before meeting tolerance. The application stays
paused, time and bodies remain unchanged, and the trial is reported as rejected. Scroll down for the
step-failure indicator. Set the minimum back to `1e-12`, maximum to `1e100`, and use the default
tolerances (`1e-8`, `1e-10`, `1e-10`), then press **Step** to recover.
Setting the attempt limit to `1` can similarly expose an attempt-budget failure for a demanding step.

Failed outer steps never commit partial accepted work. Fixed methods also reject non-finite candidate states.
These bounds prevent unbounded retry loops; they do not guarantee a particular frame time for large systems.

## 5. One engine for desktop, prediction and headless execution

**Implementation:** desktop and headless execution use the controller's shared simulator. Prediction
copies the simulator, including numerical settings, and calls the same `step()` implementation.
Changing adaptive settings invalidates a cached forecast. No separate forecast physics has been added.

**Visible test:** while paused, select a body, press `P`, and compare the forecast with subsequent
playback. Repeat for all four methods. Enabling prediction must not advance live time or move live bodies.
Changing an adaptive tolerance should rebuild the forecast. An unsuccessful forecast displays a warning
without changing the live scene.

Forecasts remain illustrative: long horizons retain the existing 4,096 outer-step work cap and can use a
larger outer dt than playback. The selected method/settings are shared, but preview sampling and horizon
limits mean a forecast is not a promise of point-for-point equivalence with live stepping. Adaptive trials
have their own attempt budget inside each preview step. Local error control does not remove chaotic divergence.

**Headless test:**

```powershell
.\build-s4\orbit_simulator.exe --headless --scene 2 --steps 100 --integrator verlet --json --csv --data-dir .\build-s4\manual-verlet
.\build-s4\orbit_simulator.exe --headless --scene 2 --steps 100 --integrator adaptive --rtol 1e-9 --json --csv --data-dir .\build-s4\manual-adaptive
```

Both runs end at simulation time `0.1` with three bodies. Their numerical states need not be identical,
because the methods differ. CLI flags also include `--dt`, `--substeps`, `--atol-position`,
`--atol-velocity`, `--min-step`, `--max-step`, `--max-attempts` and `--load-scene`.
An unsuccessful headless integration returns a nonzero exit code with the reason.

## 6. Visible conservation diagnostics and compatible files

**Implementation:** display total Newtonian energy, signed energy change, absolute relative energy drift,
and absolute changes in linear/angular momentum. Diagnostics use a reference captured before stepping
or on first inspection. Any committed editor edit, method change, reset or collision mutation starts
a new reference; changing only playback speed does not. The UI and JSON use the same diagnostic API.

**Visible test:** run the binary scene, pause, and inspect the simulation section. Resume and pause
again: the diagnostic changes should update. Change playback speed: the reference must not reset.
Edit a body's mass while paused: changes restart from a new reference, not from the old physical system.
Use an empty or stationary zero-gravity scene: relative energy drift can correctly be unavailable.

Relative energy is unavailable when the reference is zero or too close to cancellation at the energy scale.
The existing near-zero separation cutoff is retained, not disguised as physical collision handling;
overlaps at that cutoff invalidate the conservation interpretation. Diagnostics are indicators, not certified
error bounds. Collisions, removals and edits are not conservative closed-system evolution.

Enable JSON output and open the exported file under the chosen data directory's `exports` folder.
Its new `numerics` object contains method/settings, last-step work and conservation data.
Existing body fields and CSV columns remain unchanged. Snapshots are still latest-state files, not time series.

**Save/reopen test:** choose an integration method, change adaptive settings, save a named scene,
then reopen it. Method and settings must round-trip. New saves use schema version 3; S4 still reads
versions 1 and 2 and supplies default adaptive settings when absent. Old S3 executables are not expected
to read version 3 files. Keep S3 scene originals if they must remain usable in the archived application.

## Automated checks

```powershell
ctest --test-dir build-s4 --output-on-failure
.\build-s4\orbitsimlite_numerical_tests.exe
powershell -NoProfile -ExecutionPolicy Bypass -File .\tests\windows_numerical_smoke.ps1
```

CTest includes the original four suites, the new numerical suite, four real headless launches,
four native C++ checks of their JSON/CSV results, and one expected-failure launch.
The desktop driver requires an unlocked Windows desktop and takes control of the mouse and keyboard
briefly. Do not interact during it. It closes only its own test process and uses isolated test data.
Its screenshots and state records are in `build-s4/test-results/ui-smoke`, excluded from Git.

CI builds the headless tests on the configured three OS families with no Python setup. Local Windows
success does not establish that a remote Linux/macOS CI run has completed.
