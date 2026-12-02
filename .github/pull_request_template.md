## Summary

<!-- Describe the code changes introduced by this PR and their technical motivation. Keep all descriptions strictly focused on the repository code. -->

## Type of Change

- [ ] `feat`: New feature
- [ ] `fix`: Bug fix
- [ ] `perf`: Performance or overhead improvement
- [ ] `refactor`: Code refactoring without functional changes
- [ ] `test`: Adding or updating tests
- [ ] `docs`: Documentation update
- [ ] `build` / `ci`: Build system or CI configuration

## Affected Modules

- [ ] `device` (device profile, hardware topology, sensor capability detection)
- [ ] `metrics` (CPU cores/threads, RAM, disk/storage, GPU, power/thermal, snapshots)
- [ ] `events` (event points, scopes, NDJSON trigger protocol)
- [ ] `core` (clock, ring buffer, session, sampling engine)
- [ ] `isolation` (baseline calibration, attribution, statistics)
- [ ] `workload` (tool harness, process runner, probes, assertions)
- [ ] `exporters` (CSV, JSON, LaTeX, Markdown)
- [ ] `cli` / `c_api`
- [ ] `build` / `docs`

## Verification

<!-- List the build commands, unit tests, or self-calibration checks executed to validate these changes. -->

- [ ] Built cleanly in Release/Debug (`cmake --build build`)
- [ ] Unit tests pass (`ctest --test-dir build --output-on-failure`)
- [ ] Verified no measurable regression in profiler overhead (if touching hot path)

## Checklist

- [ ] Code follows the repository style and C++20 guidelines
- [ ] Public headers, comments, and documentation describe only the code itself
- [ ] No temporary, local, or unrelated files are included in the diff
- [ ] Documentation updated if public APIs, CLI flags, or export schemas changed
