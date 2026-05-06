# MDC Roundview Stitcher

This project wraps the CANN VPC roundview stitching API into a small C++17
library plus a raw-file executable.

Target API family:

- `hi_mpi_vpc_create_chn`
- `hi_mpi_vpc_set_roundview_stitching_param`
- `hi_mpi_vpc_roundview_stitching`
- `hi_mpi_vpc_get_process_result`
- `hi_mpi_vpc_destroy_chn`
- `hi_mpi_dvpp_malloc` / `hi_mpi_dvpp_free`

The code assumes CANN 8.5+ style structures where
`hi_roundview_stitching_param` contains `imp_conf`, `lut_conf`,
`gain_conf`, `stitch_table_type`, and `mini_order`.

## Build

Dependencies:

- CANN / Ascend toolkit with `acl/acl.h` and `acl/dvpp/hi_dvpp.h`.
- `tomlplusplus` for TOML parsing. Prefer an installed CMake package exporting
  `tomlplusplus::tomlplusplus`; otherwise vendor the header-only library under
  `third_party/tomlplusplus/include/toml++/toml.hpp`.

```bash
export ASCEND_TOOLKIT_HOME=/usr/local/Ascend/ascend-toolkit/latest
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

If the toolkit is installed somewhere else, pass it explicitly:

```bash
cmake -S . -B build -DASCEND_TOOLKIT_HOME=/path/to/ascend-toolkit/latest
```

If `tomlplusplus` is vendored elsewhere, pass:

```bash
cmake -S . -B build \
  -DMDC_STITCH_TOMLPLUSPLUS_VENDOR_DIR=/path/to/tomlplusplus
```

## Run one raw-frame test

Prepare four raw input images, one IPM or LUT table, then edit
`configs/roundview.example.toml`.

```bash
./build/roundview_stitch configs/roundview.example.toml
```

The executable reads the four input frames, copies them into DVPP memory,
configures the stitching table, runs one VPC task, waits for completion, and
writes the output raw frame.

To convert ordinary RGB image files into the raw input format from the TOML
`[input]` section:

```bash
python3 -m pip install pillow
python3 scripts/rgb_to_raw_input.py front.png frames/front.nv12 \
  --config configs/roundview.example.toml --resize
```

The script supports `nv12`, `nv21`, `rgb888`, and `bgr888`. For the roundview
input path, use `nv12` or `nv21` to match the runtime validation.

## Run a direct mock API call

For a minimal call-path test without the `RoundviewStitcher` wrapper, build and
run the standalone mock example:

```bash
cmake -S . -B build -DMDC_STITCH_BUILD_EXAMPLES=ON
cmake --build build -j
./build/direct_roundview_mock
```

The example allocates four synthetic NV12 input frames in DVPP memory, creates a
zero-filled mock IPM table, calls
`hi_mpi_vpc_set_roundview_stitching_param`, then calls
`hi_mpi_vpc_roundview_stitching` and waits for the task result. The mock table
is only for interface testing, not for producing a calibrated surround-view
image.

## TOML schema

`[runtime]`

- `device_id`: Ascend device id.
- `vpc_channel`: VPC channel id.
- `channel_queue_depth`: channel attribute `attr`.
- `submit_timeout_ms`: timeout for `hi_mpi_vpc_roundview_stitching`.
- `wait_timeout_ms`: timeout for `hi_mpi_vpc_get_process_result`.
- `manage_acl`: set `false` if the vehicle process already owns ACL init and context.
- `manage_dvpp_sys`: set `false` if the vehicle process already called `hi_mpi_sys_init`.
- `acl_config_path`: optional ACL init config path.

`[input]`

- `width`, `height`: source image size. All four cameras must match.
- `width_stride`, `height_stride`: source image stride.
- `format`: `nv12` or `nv21`.

`[output]`

- `width`, `height`: stitched image size.
- `width_stride`, `height_stride`: output stride.
- `format`: `nv12`, `nv21`, `rgb888`, or `bgr888`.

`[stitch_table]`

- `type`: `ipm` or `lut_type1`.
- `path`: table binary path.
- `bytes`: optional table byte size override. Use `0` for default checks.
- `ipm_entry_count`: optional IPM entry count override. Default is `output.width * output.height`.
- `mini_order`: set `true` for the CANN mini table mode. In this mode `ipm_entry_count` must be explicit.
- `blend_path`: required for `lut_type1`.
- `blend_bytes`: optional blend table byte size override. Default is `output.width * output.height`.

`[file_io]`

- `input_paths`: four raw input files ordered as front, right, rear, left. The order must match the table generator.
- `output_path`: output raw frame path.
- `compact_input_files`: set `true` when raw files have no stride padding but TOML stride is larger than width.

## Vehicle integration

Use the library directly when camera frames already live in device/DVPP memory:

```cpp
mdc_stitch::RoundviewConfig cfg =
    mdc_stitch::RoundviewConfig::loadFromToml("roundview.toml");

cfg.runtime.manage_acl = false;
cfg.runtime.manage_dvpp_sys = false;

mdc_stitch::RoundviewStitcher stitcher(cfg);

std::array<hi_vpc_pic_info, 4> src = {
    mdc_stitch::makePicInfo(front_device_addr, cfg.input),
    mdc_stitch::makePicInfo(right_device_addr, cfg.input),
    mdc_stitch::makePicInfo(rear_device_addr, cfg.input),
    mdc_stitch::makePicInfo(left_device_addr, cfg.input),
};

hi_vpc_pic_info dst = mdc_stitch::makePicInfo(output_device_addr, cfg.output);
stitcher.stitch(src, dst);
```

The stitching table is loaded once in the constructor and must remain valid
for the lifetime of `RoundviewStitcher`. The class serializes calls on one VPC
channel because the CANN roundview API does not allow multiple in-flight tasks
on the same channel.

## Table generation boundary

The TOML does not contain camera distortion coefficients. Camera intrinsics,
distortion, extrinsics, ground model, bird-view range, and blend weights are
inputs to the offline calibration/table-generation step. This runtime only
loads the generated IPM/LUT table and sends it to VPC.
