# MachineMetrics

**MachineMetrics** is a lightweight C++ laboratory and profiling framework for measuring, isolating, and exporting the resource consumption of AI/ML models and inference engines over time.

Designed to minimize the observer effect, MachineMetrics combines a low-overhead native telemetry core with unit-test instrumentation and an external experiment runner. Given a workload and a set of inputs, it records outputs alongside synchronized time-series hardware and OS metrics, decomposes consumption across system, engine, and model layers, and exports reproducible datasets for technical reports and academic papers.

## Key Capabilities

- **Automatic Device Analysis (`analyze_device`):** Inspects the host hardware and OS capabilities before building metrics—CPU physical cores and logical thread topology, cache hierarchy, ISA extensions, frequency scaling/governor, total/available RAM and swap, block storage devices and filesystems, GPU/APU memory and sensors, and available Linux telemetry interfaces (`procfs`, `PSI`, `powercap`/RAPL, DRM `hwmon`, `cgroups v2`, optional `NVML`/`ROCm`/`perf`).
- **Composable Resource Metric Functions:** Exposes each telemetry domain as a dedicated, low-overhead C++20 function (also available via C ABI and CLI):
  - **Processor (Cores & Threads):** System-wide and per-core / per-logical-thread utilization, per-thread frequency, process-tree CPU usage, per-`TID` thread breakdown, context switches, CPU pressure (`PSI`), and thread oversubscription ratio relative to physical cores.
  - **Memory (RAM):** System memory and swap pressure (`PSI`), process-tree `RSS`, `PSS`, `PssAnon` (heap/KV-cache/activations), `PssFile` (`mmap` weights), `Private_Dirty`, peak memory, page faults, and percentage of device RAM.
  - **Disk & Storage:** Block-device throughput (`MB/s`), IOPS, I/O pressure (`PSI`), logical (`rchar`/`wchar`) vs. physical (`read_bytes`/`write_bytes`) process I/O, and storage footprint measurement for models, caches, and artifacts.
  - **GPU / Accelerator & Power / Thermal:** Optional GPU utilization, VRAM/GTT usage, clock frequency, temperature, hardware power draw (`W`), energy (`J`), and thermal throttling detection when supported by the device.
- **Low-Overhead Native Core (C++20):** Pre-allocated lock-free ring buffers, monotonic high-resolution clocks, cached file descriptors, and zero-I/O critical measurement windows to avoid distorting target workloads.
- **Model vs. Inference Engine Isolation:** Supports baseline calibration, phase-level decomposition (`init`, `model_load`, `prefill`, `decode`, `idle`), memory separation between mapped weights and dynamic buffers, and differential A/B comparison across engines and models.
- **Event-Driven Laboratory & Unit-Test Workflows:**
  - **Code as Event Points:** Wrap any tool or function with a series of inputs so its execution acts as an event trigger—starting synchronized sampling, marking lifecycle stages (`engine_spawn`, `model_load`, `input_begin`, `prefill`, `decode`, `input_end`), and correlating `code/event + input → output + resource time series`.
  - **Embedded Library & C ABI:** Instrument C++ unit tests or native benchmarks directly with `ToolLab`, `EventScope`, composable metric functions, and resource budget assertions, or call from other languages via the C ABI or NDJSON event pipe.
  - **External Experiment Runner (`mm-lab`):** Execute reproducible experiment specifications (`spec`), HTTP/SSE inference probes (`probe`), command runs (`run`), baseline calibrations (`calibrate`), and differential A/B comparisons (`compare`) without modifying target code.
  - **Native C++ Studio GUI (`mm-studio`):** Optional lightweight Dear ImGui + ImPlot + GLFW3 desktop laboratory with an embedded Code Lab (Python, Node.js, C++20, Bash), editable Inputs list, real-time CPU/per-thread/RAM/disk/power oscilloscopes, Dual Mode (*Live Monitor* vs. *Clean Lab* with paused rendering), output directory selection, 1-click export, and visual A/B comparison.
- **Publication-Ready Exports:** Generates structured `CSV` and `JSON`/`JSONL` time series, event logs, input/output records, reproducible device/software manifests, summary statistics (`mean`, `std`, `p50`, `p95`, `p99`, 95% CI, `TTFT`, `TPOT`, `J/token`, `tok/s/W`, `EDP`), `Markdown` summaries, and `LaTeX` (`booktabs`) tables.

## Architecture Overview

```text
include/machinemetrics/
├── device/      # DeviceProfile and analyze_device() hardware/sensor inspection
├── metrics/     # Composable functions: cpu (cores/threads), memory (RAM), disk, gpu, power, snapshot
├── events/      # EventKind, EventEmitter, EventScope (RAII), NDJSON event protocol
├── core/        # Clock, lock-free SPSC ring buffer, LabSession, SamplingEngine
├── isolation/   # Baseline calibration, phase attribution, statistical aggregation
├── workload/    # ToolLab harness, process runner, HTTP/SSE probe, resource assertions
├── exporters/   # CSV, JSON/JSONL, LaTeX, Markdown
└── c_api.h      # Stable C ABI for foreign language bindings
src/             # C++20 core implementations
apps/
├── mm_lab/      # CLI experiment runner (device, calibrate, run, probe, compare, spec)
└── mm_studio/   # Optional native C++20 GUI (Dear ImGui + ImPlot + GLFW3)
tests/           # Unit and self-calibration tests
```

## Telemetry Domains & Isolation Layers

MachineMetrics attributes measured consumption across explicit layers:

| Layer | Description |
| :--- | :--- |
| **L0 — System Idle** | Background OS and hardware baseline recorded before workload execution. |
| **L1 — Profiler Overhead** | Self-calibrated cost of the measurement sampler. |
| **L2 — Engine Static** | Runtime startup, server/framework memory, thread pools, and shared libraries. |
| **L3 — Model Static** | Weight loading (`RssFile` / `mmap`) and KV-cache / scratchpad allocation (`RssAnon`). |
| **L4 — Engine Dynamic** | Transport, serialization, tokenization, scheduling, and grammar/framework overhead. |
| **L5 — Model Dynamic** | Active compute and memory-bandwidth consumption across `prefill` and `decode` phases. |

> **Note on Linux Hardware Counters:** Some sensors (such as `/sys/class/powercap/intel-rapl/*/energy_uj` and `perf_event_open`) are restricted by default on hardened kernels. MachineMetrics detects sensor availability automatically, degrades gracefully when a collector lacks permissions, and records exact sensor status in the run manifest.

## Requirements

- Linux (x86_64 or arm64)
- C++20 compiler (`g++ >= 11` or `clang++ >= 14`)
- `CMake >= 3.20` and `Ninja` (or `Make`)

## Building

### Headless Library, C ABI & CLI (`mm-lab`)

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

### With Native C++ Studio GUI (`mm-studio`)

Requires OpenGL and GLFW3 development packages (`glfw3`, `opengl`):

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DMM_BUILD_GUI=ON
cmake --build build
./build/mm-studio
```

The Studio uses a system sans-serif font for the interface and a monospace font for code, console, and device output (Inter, Noto, DejaVu, or Liberation, whichever is installed), falling back to the built-in Dear ImGui font. Set `MM_STUDIO_FONT` or `MM_STUDIO_MONO_FONT` to a `.ttf`/`.otf` path to override either one.

## Contributing

Contributions must keep commits, Pull Requests, code comments, and documentation focused strictly on the codebase and its technical behavior.

### Commit Template

Configure the repository commit template locally before committing:

```bash
git config commit.template .gitmessage
```

### Pull Requests

Use the Pull Request template in [`.github/pull_request_template.md`](.github/pull_request_template.md) and ensure all unit tests and formatting checks pass before requesting review.

## License

See repository license metadata for usage terms.
