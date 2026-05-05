#include "mdc_stitch/config.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string_view>
#include <vector>

#include <toml++/toml.hpp>

namespace mdc_stitch {
namespace {

std::string lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

toml::table parseTomlFile(const std::string& path)
{
    try {
        return toml::parse_file(path);
    } catch (const toml::parse_error& e) {
        throw std::runtime_error("failed to parse TOML config " + path + ": " + std::string(e.what()));
    }
}

template <typename T>
T requireTomlValue(const toml::table& doc, std::string_view key)
{
    const auto node = doc.at_path(key);
    if (!node) {
        throw std::runtime_error("missing required TOML value: " + std::string(key));
    }
    const auto value = node.value<T>();
    if (!value) {
        throw std::runtime_error("invalid TOML value type for: " + std::string(key));
    }
    return *value;
}

template <typename T>
T getTomlValue(const toml::table& doc, std::string_view key, T fallback)
{
    const auto node = doc.at_path(key);
    if (!node) {
        return fallback;
    }
    const auto value = node.value<T>();
    if (!value) {
        throw std::runtime_error("invalid TOML value type for: " + std::string(key));
    }
    return *value;
}

std::vector<std::string> getStringArray(const toml::table& doc, std::string_view key)
{
    const auto node = doc.at_path(key);
    if (!node) {
        return {};
    }
    const toml::array* array = node.as_array();
    if (array == nullptr) {
        throw std::runtime_error("invalid TOML array type for: " + std::string(key));
    }

    std::vector<std::string> values;
    values.reserve(array->size());
    for (const toml::node& item : *array) {
        const auto value = item.value<std::string>();
        if (!value) {
            throw std::runtime_error("invalid TOML string array element for: " + std::string(key));
        }
        values.push_back(*value);
    }
    return values;
}

uint32_t getRequiredU32(const toml::table& doc, const std::string& key)
{
    const int64_t value = requireTomlValue<int64_t>(doc, key);
    if (value < 0 || value > 0xffffffffLL) {
        throw std::runtime_error("TOML value out of uint32 range: " + key);
    }
    return static_cast<uint32_t>(value);
}

uint32_t getU32(const toml::table& doc, const std::string& key, uint32_t fallback)
{
    const int64_t value = getTomlValue<int64_t>(doc, key, fallback);
    if (value < 0 || value > 0xffffffffLL) {
        throw std::runtime_error("TOML value out of uint32 range: " + key);
    }
    return static_cast<uint32_t>(value);
}

uint64_t getU64(const toml::table& doc, const std::string& key, uint64_t fallback)
{
    const int64_t value = getTomlValue<int64_t>(doc, key, static_cast<int64_t>(fallback));
    if (value < 0) {
        throw std::runtime_error("TOML value out of uint64 range: " + key);
    }
    return static_cast<uint64_t>(value);
}

ImageShape loadShape(const toml::table& doc, const std::string& section)
{
    ImageShape shape;
    shape.width = getRequiredU32(doc, section + ".width");
    shape.height = getRequiredU32(doc, section + ".height");
    shape.width_stride = getU32(doc, section + ".width_stride", shape.width);
    shape.height_stride = getU32(doc, section + ".height_stride", shape.height);
    shape.format = pixelFormatFromString(requireTomlValue<std::string>(doc, section + ".format"));
    return shape;
}

void validateShape(const ImageShape& shape, const std::string& name)
{
    if (shape.width < 10 || shape.height < 6 || shape.width > 4096 || shape.height > 4096) {
        throw std::runtime_error(name + " width/height must be in CANN roundview range");
    }
    if (shape.width_stride < shape.width || shape.height_stride < shape.height) {
        throw std::runtime_error(name + " stride must be greater than or equal to image size");
    }
}

void validateInputFormat(PixelFormat format)
{
    if (format != PixelFormat::Nv12 && format != PixelFormat::Nv21) {
        throw std::runtime_error("roundview input format must be nv12 or nv21");
    }
}

}  // namespace

PixelFormat pixelFormatFromString(const std::string& value)
{
    const std::string v = lower(value);
    if (v == "nv12" || v == "yuv420sp") {
        return PixelFormat::Nv12;
    }
    if (v == "nv21" || v == "yvu420sp") {
        return PixelFormat::Nv21;
    }
    if (v == "rgb888" || v == "rgb") {
        return PixelFormat::Rgb888;
    }
    if (v == "bgr888" || v == "bgr") {
        return PixelFormat::Bgr888;
    }
    throw std::runtime_error("unsupported pixel format: " + value);
}

std::string pixelFormatToString(PixelFormat format)
{
    switch (format) {
        case PixelFormat::Nv12:
            return "nv12";
        case PixelFormat::Nv21:
            return "nv21";
        case PixelFormat::Rgb888:
            return "rgb888";
        case PixelFormat::Bgr888:
            return "bgr888";
    }
    throw std::runtime_error("unknown pixel format");
}

uint64_t imageBufferSize(const ImageShape& shape)
{
    const uint64_t plane = static_cast<uint64_t>(shape.width_stride) * shape.height_stride;
    switch (shape.format) {
        case PixelFormat::Nv12:
        case PixelFormat::Nv21:
            return plane * 3 / 2;
        case PixelFormat::Rgb888:
        case PixelFormat::Bgr888:
            return plane * 3;
    }
    throw std::runtime_error("unknown pixel format");
}

RoundviewConfig RoundviewConfig::loadFromToml(const std::string& path)
{
    const toml::table doc = parseTomlFile(path);

    RoundviewConfig config;
    config.runtime.device_id = static_cast<int32_t>(getTomlValue<int64_t>(doc, "runtime.device_id", config.runtime.device_id));
    config.runtime.vpc_channel = static_cast<int32_t>(getTomlValue<int64_t>(doc, "runtime.vpc_channel", config.runtime.vpc_channel));
    config.runtime.channel_queue_depth = getU32(doc, "runtime.channel_queue_depth", config.runtime.channel_queue_depth);
    config.runtime.submit_timeout_ms =
        static_cast<int32_t>(getTomlValue<int64_t>(doc, "runtime.submit_timeout_ms", config.runtime.submit_timeout_ms));
    config.runtime.wait_timeout_ms =
        static_cast<int32_t>(getTomlValue<int64_t>(doc, "runtime.wait_timeout_ms", config.runtime.wait_timeout_ms));
    config.runtime.manage_acl = getTomlValue<bool>(doc, "runtime.manage_acl", config.runtime.manage_acl);
    config.runtime.manage_dvpp_sys = getTomlValue<bool>(doc, "runtime.manage_dvpp_sys", config.runtime.manage_dvpp_sys);
    config.runtime.acl_config_path = getTomlValue<std::string>(doc, "runtime.acl_config_path", config.runtime.acl_config_path);

    config.input = loadShape(doc, "input");
    config.output = loadShape(doc, "output");

    const std::string table_type = lower(getTomlValue<std::string>(doc, "stitch_table.type", "ipm"));
    if (table_type == "ipm") {
        config.stitch_table.type = StitchTableType::Ipm;
    } else if (table_type == "lut_type1" || table_type == "lut") {
        config.stitch_table.type = StitchTableType::LutType1;
    } else {
        throw std::runtime_error("unsupported stitch_table.type: " + table_type);
    }
    config.stitch_table.path = requireTomlValue<std::string>(doc, "stitch_table.path");
    config.stitch_table.bytes = getU64(doc, "stitch_table.bytes", 0);
    config.stitch_table.ipm_entry_count = getU32(doc, "stitch_table.ipm_entry_count", 0);
    config.stitch_table.mini_order = getTomlValue<bool>(doc, "stitch_table.mini_order", false);
    config.stitch_table.blend_path = getTomlValue<std::string>(doc, "stitch_table.blend_path", "");
    config.stitch_table.blend_bytes = getU64(doc, "stitch_table.blend_bytes", 0);

    const std::vector<std::string> inputs = getStringArray(doc, "file_io.input_paths");
    if (!inputs.empty()) {
        if (inputs.size() != config.file_io.input_paths.size()) {
            throw std::runtime_error("file_io.input_paths must contain exactly four image paths");
        }
        std::copy(inputs.begin(), inputs.end(), config.file_io.input_paths.begin());
    }
    config.file_io.output_path = getTomlValue<std::string>(doc, "file_io.output_path", "");
    config.file_io.compact_input_files = getTomlValue<bool>(doc, "file_io.compact_input_files", false);

    validateShape(config.input, "input");
    validateShape(config.output, "output");
    validateInputFormat(config.input.format);
    return config;
}

void RoundviewConfig::validateForFileApp() const
{
    for (const std::string& path : file_io.input_paths) {
        if (path.empty()) {
            throw std::runtime_error("file_io.input_paths is required for the roundview_stitch app");
        }
    }
    if (file_io.output_path.empty()) {
        throw std::runtime_error("file_io.output_path is required for the roundview_stitch app");
    }
}

}  // namespace mdc_stitch
