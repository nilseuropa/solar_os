+++
id = "inference"
title = "Model inference"
section = "api"
summary = "Load resident models from storage for tensor inference and speech recognition"
keywords = "inference espdl cactus whistle stt model tensor neural network quantization python lua"
packages_any = ["service_inference"]
agent_reference_sections = true
+++
# Model inference

[Python API](python.md) · [Lua API](lua.md)

## Quick reference

- Enable `inference` (`service.inference`) on ESP32-S3, ESP32-P4 and ESP32-S31 with PSRAM.
- `model backend` shows whether the engine is built in or supplied by a library.
- When the engine is absent, use `pkg install espdl`, then load a model normally.
- `solaros.inference.load(path)` loads a compatible `.espdl` file and returns
  a resident integer handle; `close(handle)` releases it.
- On ESP32-P4, ESP32-S3 or ESP32-S31, load a supported Whistle `.cact` file with the `cactus` library and use `stt` for local speech recognition.
- `inputs(handle)` and `outputs(handle)` describe named tensors.
- `run(handle, inputs)` accepts every named input and returns owned output
  buffers, tensor descriptors, and native timing statistics.
- Use `reset(handle)` for stateful operators and explicit `unload(handle)` to release a model.
- `list()` discovers resident handles; `find(path)` locates a loaded model or bundle.
- `load_bundle` and `run_bundle` provide native manifest validation and built-in adapters.

The shell's `model list` shows resident models and, when the attached camera
advertises a processor provider, a separate accelerator slot overview. This does
not change the inference API's `list()` result, which contains resident model handles.

## Availability and ownership

The `full` flavor includes the `inference` group on ESP32-S3, ESP32-P4 and ESP32-S31 boards with PSRAM.
Custom flavors can select this group too. Camera and display hardware are
optional. Put compatible `.espdl` model files on a mounted SolarOS storage volume.

The `full` flavor uses the downloadable `espdl` library. Custom flavors can
select the `inference_backend` group (`backend.inference-espdl`) to include the
engine in firmware. Choose an application partition large enough for that
flavor; the full P4 built-in image exceeds the standard 7 MiB OTA slot.
The shell, Python, Lua, native clients, and bundle adapters
use the same APIs in both configurations.
Building the engine into a custom firmware image requires the
[solaros-espdl checkout](https://github.com/vulcanlogic/solaros-espdl) beside
SolarOS, or `SOLAROS_ESPDL_DIR` pointing to its location.

On firmware using the library, mount storage and install it from a signed
catalog available for your firmware version:

```text
pkg install espdl
model backend
model load /sdcard/model.espdl
```

Loading a model acquires the installed library without network access. Model
loading never downloads an engine automatically. Models keep it in use until
unloaded. After closing all models, `pkg unload espdl` releases the engine's
code and private runtime memory; the installed file remains available for the
next load. `pkg remove espdl` also removes the file. Both commands refuse an
engine still used by a model. Built-in firmware uses its built-in engine even
when an external library is installed.

`load` returns an integer handle. The model file and workspace stay resident
in native memory until explicit `unload(handle)`/`close(handle)`,
`unload_all()`/`close_all()`, or reboot. The OS owns models. Python, Lua, shell
commands, and native clients can use the same handles across client lifetimes.
Exiting a script cancels its pending request but leaves models loaded. Closed handles are invalid and are never
reused during that boot. Removing or replacing a file does not change an
already resident model; explicitly unload and reload to use the new file.

The backend is ESP-DL 3.3.13, with kernels for each supported processor. Models must be exported
for the device target and compatible operators. The loader accepts unencrypted,
single-model EDL1 and EDL2 containers. Packed and encrypted containers are
unsupported. File structure and bounded static interfaces are checked before
ESP-DL construction; this is not a sandbox for arbitrary model graphs. Use
models from a trusted exporter and validate their numerical behavior.

## API

Python and Lua expose the same module functions:

| Function | Result or effect |
| --- | --- |
| `load(path[, timeout_ms])` | Load from a shell-style storage path; return an integer handle |
| `list()` | List all resident handles |
| `find(path)` | First handle loaded from the resolved path, or Python `None` / Lua `nil` |
| `load_bundle(path[, timeout_ms])` | Validate and load a bundle manifest; return a resident handle |
| `run_bundle(handle, inputs[, timeout_ms])` | Prepare declared inputs, infer, and decode built-in results |
| `info(handle)` | Backend, identity, references, memory estimates, and named input/output descriptors |
| `inputs(handle)` | Map of input names to tensor descriptors |
| `outputs(handle)` | Map of output names to tensor descriptors |
| `run(handle, inputs[, timeout_ms])` | Owned output tensors and native timing statistics |
| `reset(handle)` | Reset stateful operators while keeping the model resident |
| `set_mode(handle, mode)` | Select `"single"`, `"auto"`, or `"dual"` execution for subsequent runs |
| `unload(handle)` / `close(handle)` | Explicitly release one unreferenced model |
| `unload_all()` / `close_all()` | Explicitly release every unreferenced resident model |

`info` contains `backend`, `backend_version`, `target` (the device processor), `model_bytes`,
`internal_bytes`, `external_bytes`, `inputs`, and `outputs`. It also exposes
`path`, `references`, `bundle`, `bundle_id`, `bundle_version`, and an
`image_inputs` map. Metadata is a client-owned snapshot; later mode changes
or unloading do not change a previously returned record. Memory figures
are the observed free-heap difference across loading, not peak requirements;
other activity and shared operator registration can affect them.

`mode` reports the selected execution mode, initially `"single"`. `"auto"`
lets ESP-DL choose parallel execution for suitable operators; `"dual"` requests
splitting supported operators between available cores on dual-core devices. Operators that cannot split
still execute on one core. SIMD acceleration is available in all modes.
For example, call `solaros.inference.set_mode(model, "auto")` before `run`.
Mode changes do not reload or reset a model.

Dual-core worker storage is allocated on first parallel dispatch and reused
across runs and resident models. It is released when the last resident model
is explicitly unloaded. Load-time memory estimates exclude
this later allocation. Built-in ESP32-S3 SIMD kernels execute from cached firmware
flash; model tensors and workspace use PSRAM.

Every tensor descriptor contains:

| Field | Meaning |
| --- | --- |
| `dtype` | Element type, such as `int8`, `int16`, or `float32` |
| `shape` | Dimensions in the model's native axis order |
| `bytes` | Required dense buffer length |
| `exponents` | ESP-DL power-of-two quantization exponents; empty for floating-point and Boolean ports |

Buffers contain contiguous, row-major, little-endian elements. Shapes have no
implicit image meaning. Supported descriptor types are `int8`, `uint8`,
`int16`, `uint16`, `int32`, `uint32`, `int64`, `uint64`, `float16`, `float32`,
`float64`, and `bool`; individual operators support a subset of these types.

For quantized tensors, `real_value = stored_value * 2**exponent`, with zero
point zero. A single exponent applies to the whole tensor. Per-channel
exponents are exposed as exported; use the model's contract for their axis.
Raw `run` passes tensors without normalization, quantization, layout conversion,
classification, or detection postprocessing. `run_bundle` performs the adapters
declared by a validated bundle in the native service.

The optional image adapter `prepare_image(handle, input_name, image[, options])`
performs native preprocessing when `media.image` is also enabled. It is separate
from raw `run`; see [Model bundles and pipelines](model-bundles.md) for options,
contracts, result adapters, and resident file/stream execution.

## Shell and native clients

```text
model bundle /dl/models/imagenet/bundle.json
model list
model info 1
model mode 1 auto
model unload 1
```

`model load` loads raw `.espdl` and supported `.cact` files; `model unload all` explicitly releases
all resident models. `model load` defaults to 10000 ms for ESP-DL and 60000 ms for Cactus, and `model bundle` to
60000 ms; an optional trailing `timeout_ms` overrides either. Loading creates a new instance; use `find` or a known
handle to reuse an existing one. Mode changes and resets affect that shared
instance. Native jobs can retain/release a model through the service API.
A retained model cannot be unloaded; unload reports busy. Unloading all models
checks every reference first, so a retained model prevents any partial unload.

## Local speech recognition

Enable the `stt` group (`service.stt`) and install the `cactus` resident library
on ESP32-P4, ESP32-S3 or ESP32-S31. The provider supports the full and four-decoder-layer Whistle
exports described in the [Cactus provider repository](https://github.com/vulcanlogic/solaros-cactus).
Put the model on a mounted storage volume and load it using the model manager.
If the model does not fit in PSRAM, a compatible Cactus library reads weights
from the open model file and keeps a bounded tensor cache in PSRAM. Use SD
storage on the ESP32-S3 and keep the volume mounted while the model is loaded.
The four-layer model and shorter clips reduce inference memory requirements.
SD-backed inference may take considerably longer than RAM-backed inference.
Speech recognition allows up to four minutes per transcription and can be
cancelled through the shell.

The Zoo offers target-specific D4 bundles `whistle-d4-p4`, `whistle-d4-s3` and
`whistle-d4-s31`, plus `whistle-full-p4` and `whistle-full-s31` for larger-memory
targets. Use `zoo install whistle-d4-s31 1.0.0` on ESP32-S31 and `model bundle`
with the installed manifest path. Install the Cactus library with `pkg install cactus`. The Zoo's staged ZIP
installation needs enough free storage for both the downloaded and unpacked
bundle. Use SD storage for these releases.

```text
model load /sdcard/whistle-d4.cact
model info 1
stt status
stt transcribe /sdcard/speech.wav --model 1 --language en
stt listen --model 1 --duration 5
model unload 1
```

Whistle accepts up to eight seconds of audio at a time. The STT service converts
8-bit or 16-bit PCM WAV files, or a microphone stream, to the loaded model's
required mono sample rate. Omit `--model` when exactly one transcription model
is loaded. Omit `--language` for automatic language detection. Whistle supports
English, German, French, Spanish, Italian, Dutch and Polish.

In Python and Lua the `solaros.stt` module exposes `transcribe(path[, model[, language]])`
and `listen(seconds[, model[, stream[, language]]])`. Results include `text`,
`language`, `token_count` and `inference_us`. Native clients can also call the
`stt` service with mono PCM samples directly. Transcription runs locally and can
be cancelled through the requesting client. The model stays resident until
explicitly unloaded.

## Named inputs and owned outputs

`run` requires every input exactly once, keyed by its exported name. Supply
raw Python buffer objects or Lua binary strings to interpret bytes using the
model's port descriptor. Alternatively, supply typed records:

```python
{"data": buffer, "dtype": "int8", "shape": [2, 4], "exponents": [0]}
```

Typed records require `data`, `dtype`, and `shape`. Optional `bytes` must equal
the buffer length. Optional `exponents` must match the port; omission inherits
the port's quantization. Unknown fields, wrong names, missing inputs, mismatched
types/shapes/quantization, and incorrect lengths raise errors.

The result contains `outputs`, a map of names to descriptors plus `data`.
Python output data is `bytes`; Lua output data is a binary string. Output
data and metadata remain valid across subsequent runs, resets, and model
closure. Each call copies its outputs into the interpreter, so large outputs
must also fit its heap. Inputs are borrowed only until the synchronous call
returns.

`input_us`, `inference_us`, `output_us`, and `elapsed_us` report native copying
and execution time, including cooperative yields. They exclude interpreter
argument conversion, returned-object construction, and task startup.

## Python example

This example assumes a model with two int8 inputs `a`, `b`, each shaped `[2,4]`,
and an output named `sum`. Inspect the descriptors for other models.

```python
from solaros import inference
import struct

model = inference.load("/sdcard/models/arithmetic_int8.espdl")
try:
    print(inference.inputs(model))
    a = struct.pack("<8b", 1, -2, 3, 4, -5, 6, 7, -8)
    b = struct.pack("<8b", 2, 3, -4, 1, 6, -2, 0, 4)
    result = inference.run(model, {
        "a": {"data": a, "dtype": "int8", "shape": [2, 4]},
        "b": b,
    })
    values = struct.unpack("<8b", result["outputs"]["sum"]["data"])
    print(values, result["inference_us"])
finally:
    inference.close(model)
```

## Lua example

```lua
local inference = solaros.inference
local model = inference.load("/sdcard/models/arithmetic_int8.espdl")
local ok, result = pcall(function()
    local a = string.pack("bbbbbbbb", 1, -2, 3, 4, -5, 6, 7, -8)
    local b = string.pack("bbbbbbbb", 2, 3, -4, 1, 6, -2, 0, 4)
    return inference.run(model, {
        a = {data = a, dtype = "int8", shape = {2, 4}},
        b = b,
    })
end)
inference.close(model)
assert(ok, result)
print(string.unpack("bbbbbbbb", result.outputs.sum.data))
```

## Limits, cancellation, and errors

The OS can hold up to four resident models in total, subject to available memory.
Each model can have up to 16 inputs and 16 outputs, rank up to eight, tensor
buffers up to 4 MiB, and names up to 127 bytes. Model files are limited to
16 MiB and graphs to 4096 operators. Interfaces use fixed positive dimensions;
dynamic input shapes are unsupported. File, workspace, interpreter heap, and
other services must all fit simultaneously.

One native inference operation runs at a time across all clients. Competing
load/run/reset/close calls report busy rather than queueing. Timeouts default
to 10000 ms and accept 1–60000 ms. Cancellation is checked during file reads
and between operators. Model construction and an individual operator are not
preempted; a call can finish later than its requested timeout. Cleanup waits
for the worker before releasing model or argument memory.

Missing files, unsupported containers/operators, invalid interfaces, allocation
failure, busy execution, and timeout raise interpreter errors. A failed load
does not publish a handle. Failed execution discards partial outputs and resets
the model's operator state; a subsequent valid call can reuse the handle.
