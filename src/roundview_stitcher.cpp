#include "mdc_stitch/roundview_stitcher.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mdc_stitch {
namespace {

uint64_t fileSize(const std::string& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        throw std::runtime_error("failed to open file: " + path);
    }
    const std::streamoff size = input.tellg();
    if (size < 0) {
        throw std::runtime_error("failed to stat file: " + path);
    }
    return static_cast<uint64_t>(size);
}

std::vector<uint8_t> readBinaryFile(const std::string& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        throw std::runtime_error("failed to open file: " + path);
    }
    const std::streamoff size = input.tellg();
    if (size < 0) {
        throw std::runtime_error("failed to stat file: " + path);
    }
    input.seekg(0, std::ios::beg);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (!data.empty() && !input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size))) {
        throw std::runtime_error("failed to read file: " + path);
    }
    return data;
}

void writeBinaryFile(const std::string& path, const std::vector<uint8_t>& data)
{
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        throw std::runtime_error("failed to create output file: " + path);
    }
    if (!data.empty()) {
        output.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    if (!output) {
        throw std::runtime_error("failed to write output file: " + path);
    }
}

uint32_t alignUp(uint32_t value, uint32_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

uint64_t compactImageSize(const ImageShape& shape)
{
    const uint64_t plane = static_cast<uint64_t>(shape.width) * shape.height;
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

std::vector<uint8_t> expandCompactImage(const std::vector<uint8_t>& compact, const ImageShape& shape)
{
    std::vector<uint8_t> padded(static_cast<size_t>(imageBufferSize(shape)), 0);
    if (shape.format == PixelFormat::Nv12 || shape.format == PixelFormat::Nv21) {
        const uint8_t* src_y = compact.data();
        const uint8_t* src_uv = compact.data() + static_cast<size_t>(shape.width) * shape.height;
        uint8_t* dst_y = padded.data();
        uint8_t* dst_uv = padded.data() + static_cast<size_t>(shape.width_stride) * shape.height_stride;
        for (uint32_t row = 0; row < shape.height; ++row) {
            std::memcpy(dst_y + static_cast<size_t>(row) * shape.width_stride,
                        src_y + static_cast<size_t>(row) * shape.width,
                        shape.width);
        }
        for (uint32_t row = 0; row < shape.height / 2; ++row) {
            std::memcpy(dst_uv + static_cast<size_t>(row) * shape.width_stride,
                        src_uv + static_cast<size_t>(row) * shape.width,
                        shape.width);
        }
        return padded;
    }

    const uint32_t row_bytes = shape.width * 3;
    const uint32_t dst_row_bytes = shape.width_stride * 3;
    for (uint32_t row = 0; row < shape.height; ++row) {
        std::memcpy(padded.data() + static_cast<size_t>(row) * dst_row_bytes,
                    compact.data() + static_cast<size_t>(row) * row_bytes,
                    row_bytes);
    }
    return padded;
}

void loadImageFileToDevice(const std::string& path, const ImageShape& shape, bool compact_input, DvppBuffer& buffer)
{
    const uint64_t expected = imageBufferSize(shape);
    const uint64_t compact_expected = compactImageSize(shape);
    const uint64_t actual = fileSize(path);
    if (actual == expected) {
        const std::vector<uint8_t> data = readBinaryFile(path);
        buffer.copyFromHost(data.data(), data.size());
        return;
    }
    if (compact_input && actual == compact_expected) {
        const std::vector<uint8_t> compact = readBinaryFile(path);
        const std::vector<uint8_t> padded = expandCompactImage(compact, shape);
        buffer.copyFromHost(padded.data(), padded.size());
        return;
    }
    throw std::runtime_error("input image size mismatch for " + path + ", actual=" + std::to_string(actual) +
                             ", expected=" + std::to_string(expected));
}

std::vector<uint8_t> readExactBinaryFile(const std::string& path, uint64_t expected_bytes)
{
    const uint64_t actual = fileSize(path);
    if (actual != expected_bytes) {
        throw std::runtime_error("file size mismatch for " + path + ", actual=" + std::to_string(actual) +
                                 ", expected=" + std::to_string(expected_bytes));
    }
    return readBinaryFile(path);
}

}  // namespace

RoundviewStitcher::RoundviewStitcher(RoundviewConfig config) : config_(std::move(config))
{
    runtime_ = std::make_unique<AclDvppRuntime>(config_.runtime);
    createChannel();
    loadAndSetStitchTable();
}

RoundviewStitcher::~RoundviewStitcher()
{
    destroyChannel();
}

void RoundviewStitcher::createChannel()
{
    hi_vpc_chn_attr attr;
    std::memset(&attr, 0, sizeof(attr));
    attr.attr = config_.runtime.channel_queue_depth;
    MDC_STITCH_CHECK_HI(hi_mpi_vpc_create_chn(static_cast<hi_vpc_chn>(config_.runtime.vpc_channel), &attr));
    channel_created_ = true;
}

void RoundviewStitcher::destroyChannel() noexcept
{
    if (!channel_created_) {
        return;
    }
    const hi_s32 ret = hi_mpi_vpc_destroy_chn(static_cast<hi_vpc_chn>(config_.runtime.vpc_channel));
    if (ret != 0) {
        std::cerr << "hi_mpi_vpc_destroy_chn failed, ret=" << ret << '\n';
    }
    channel_created_ = false;
}

void RoundviewStitcher::loadAndSetStitchTable()
{
    hi_roundview_stitching_param param;
    std::memset(&param, 0, sizeof(param));

    if (config_.stitch_table.type == StitchTableType::Ipm) {
        fillIpmParam(param);
    } else {
        fillLutParam(param);
    }

    param.gain_conf.gain_type = GAIN_NONE;
    MDC_STITCH_CHECK_HI(hi_mpi_vpc_set_roundview_stitching_param(
        static_cast<hi_vpc_chn>(config_.runtime.vpc_channel), &param));
}

void RoundviewStitcher::fillIpmParam(hi_roundview_stitching_param& param)
{
    uint32_t entry_count = config_.stitch_table.ipm_entry_count;
    if (entry_count == 0) {
        if (config_.stitch_table.mini_order) {
            throw std::runtime_error("stitch_table.ipm_entry_count is required when mini_order=true");
        }
        const uint64_t computed = static_cast<uint64_t>(config_.output.width) * config_.output.height;
        if (computed > 0xffffffffULL) {
            throw std::runtime_error("IPM entry count exceeds uint32 range");
        }
        entry_count = static_cast<uint32_t>(computed);
    }

    uint64_t expected_bytes = static_cast<uint64_t>(entry_count) * sizeof(hi_stiching_ipm_table);
    if (config_.stitch_table.bytes != 0) {
        expected_bytes = config_.stitch_table.bytes;
    }
    const std::vector<uint8_t> host_table = readExactBinaryFile(config_.stitch_table.path, expected_bytes);
    table_buffer_.allocate(host_table.size());
    table_buffer_.copyFromHost(host_table.data(), host_table.size());

    param.stitch_table_type = HI_STITCHING_TABLE_IPM;
    param.mini_order = config_.stitch_table.mini_order ? HI_MINI_ORDER_16 : HI_MINI_ORDER_1;
    param.imp_conf.src_pic_width = config_.input.width;
    param.imp_conf.src_pic_height = config_.input.height;
    param.imp_conf.dest_pic_width = config_.output.width;
    param.imp_conf.dest_pic_height = config_.output.height;
    param.imp_conf.ipm_table_len = entry_count;
    param.imp_conf.ipm_table_address = reinterpret_cast<hi_stiching_ipm_table*>(table_buffer_.data());
}

void RoundviewStitcher::fillLutParam(hi_roundview_stitching_param& param)
{
    uint64_t expected_table_bytes = config_.stitch_table.bytes;
    if (expected_table_bytes == 0) {
        expected_table_bytes = static_cast<uint64_t>(alignUp(config_.output.width * 12, 128)) * config_.output.height;
    }
    const std::vector<uint8_t> host_table = readExactBinaryFile(config_.stitch_table.path, expected_table_bytes);
    table_buffer_.allocate(host_table.size());
    table_buffer_.copyFromHost(host_table.data(), host_table.size());

    if (config_.stitch_table.blend_path.empty()) {
        throw std::runtime_error("stitch_table.blend_path is required for lut_type1");
    }
    uint64_t expected_blend_bytes = config_.stitch_table.blend_bytes;
    if (expected_blend_bytes == 0) {
        expected_blend_bytes = static_cast<uint64_t>(config_.output.width) * config_.output.height;
    }
    const std::vector<uint8_t> host_blend = readExactBinaryFile(config_.stitch_table.blend_path, expected_blend_bytes);
    blend_buffer_.allocate(host_blend.size());
    blend_buffer_.copyFromHost(host_blend.data(), host_blend.size());

    param.stitch_table_type = HI_STITCHING_TABLE_LUT_TYPE1;
    param.mini_order = config_.stitch_table.mini_order ? HI_MINI_ORDER_16 : HI_MINI_ORDER_1;
    param.lut_conf.src_pic_width = config_.input.width;
    param.lut_conf.src_pic_height = config_.input.height;
    param.lut_conf.dest_pic_width = config_.output.width;
    param.lut_conf.dest_pic_height = config_.output.height;
    param.lut_conf.lut_table_len = static_cast<hi_u32>(expected_table_bytes);
    param.lut_conf.lut = reinterpret_cast<hi_void*>(table_buffer_.data());
    param.lut_conf.blend_table_len = static_cast<hi_u32>(expected_blend_bytes);
    param.lut_conf.blend_table = reinterpret_cast<hi_u8*>(blend_buffer_.data());
}

void RoundviewStitcher::stitch(const std::array<hi_vpc_pic_info, 4>& sources, hi_vpc_pic_info& destination)
{
    std::lock_guard<std::mutex> lock(process_mutex_);

    std::array<hi_vpc_pic_info, 4> mutable_sources = sources;
    hi_roundview_stitching_pic_param pic_param;
    std::memset(&pic_param, 0, sizeof(pic_param));
    pic_param.dest_pic = &destination;
    pic_param.count = static_cast<hi_u32>(mutable_sources.size());
    pic_param.source_pic = mutable_sources.data();

    hi_u32 task_id = 0;
    MDC_STITCH_CHECK_HI(hi_mpi_vpc_roundview_stitching(
        static_cast<hi_vpc_chn>(config_.runtime.vpc_channel),
        &pic_param,
        &task_id,
        config_.runtime.submit_timeout_ms));
    MDC_STITCH_CHECK_HI(hi_mpi_vpc_get_process_result(
        static_cast<hi_vpc_chn>(config_.runtime.vpc_channel),
        task_id,
        config_.runtime.wait_timeout_ms));
}

void runFileOnce(const RoundviewConfig& config)
{
    config.validateForFileApp();
    RoundviewStitcher stitcher(config);

    std::array<DeviceImage, 4> sources;
    std::array<hi_vpc_pic_info, 4> source_pics{};
    for (size_t i = 0; i < sources.size(); ++i) {
        sources[i] = allocateDeviceImage(config.input);
        loadImageFileToDevice(config.file_io.input_paths[i], config.input, config.file_io.compact_input_files, sources[i].buffer);
        source_pics[i] = sources[i].pic;
    }

    DeviceImage destination = allocateDeviceImage(config.output);
    stitcher.stitch(source_pics, destination.pic);

    std::vector<uint8_t> output(static_cast<size_t>(imageBufferSize(config.output)));
    destination.buffer.copyToHost(output.data(), output.size());
    writeBinaryFile(config.file_io.output_path, output);
}

}  // namespace mdc_stitch
