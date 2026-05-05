#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace mdc_stitch {

enum class PixelFormat {
    Nv12,
    Nv21,
    Rgb888,
    Bgr888,
};

enum class StitchTableType {
    Ipm,
    LutType1,
};

struct ImageShape {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t width_stride = 0;
    uint32_t height_stride = 0;
    PixelFormat format = PixelFormat::Nv12;
};

struct RuntimeConfig {
    int32_t device_id = 0;
    int32_t vpc_channel = 0;
    uint32_t channel_queue_depth = 8;
    int32_t submit_timeout_ms = -1;
    int32_t wait_timeout_ms = -1;
    bool manage_acl = true;
    bool manage_dvpp_sys = true;
    std::string acl_config_path;
};

struct StitchTableConfig {
    StitchTableType type = StitchTableType::Ipm;
    std::string path;
    uint64_t bytes = 0;
    uint32_t ipm_entry_count = 0;
    bool mini_order = false;
    std::string blend_path;
    uint64_t blend_bytes = 0;
};

struct FileIoConfig {
    std::array<std::string, 4> input_paths{};
    std::string output_path;
    bool compact_input_files = false;
};

struct RoundviewConfig {
    RuntimeConfig runtime;
    ImageShape input;
    ImageShape output;
    StitchTableConfig stitch_table;
    FileIoConfig file_io;

    static RoundviewConfig loadFromToml(const std::string& path);
    void validateForFileApp() const;
};

PixelFormat pixelFormatFromString(const std::string& value);
std::string pixelFormatToString(PixelFormat format);
uint64_t imageBufferSize(const ImageShape& shape);

}  // namespace mdc_stitch
