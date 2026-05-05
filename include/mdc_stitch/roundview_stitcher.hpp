#pragma once

#include <array>
#include <memory>
#include <mutex>

#include "mdc_stitch/config.hpp"
#include "mdc_stitch/dvpp_runtime.hpp"

namespace mdc_stitch {

class RoundviewStitcher {
public:
    explicit RoundviewStitcher(RoundviewConfig config);
    ~RoundviewStitcher();

    RoundviewStitcher(const RoundviewStitcher&) = delete;
    RoundviewStitcher& operator=(const RoundviewStitcher&) = delete;

    void stitch(const std::array<hi_vpc_pic_info, 4>& sources, hi_vpc_pic_info& destination);
    const RoundviewConfig& config() const { return config_; }

private:
    void createChannel();
    void destroyChannel() noexcept;
    void loadAndSetStitchTable();
    void fillIpmParam(hi_roundview_stitching_param& param);
    void fillLutParam(hi_roundview_stitching_param& param);

    RoundviewConfig config_;
    std::unique_ptr<AclDvppRuntime> runtime_;
    DvppBuffer table_buffer_;
    DvppBuffer blend_buffer_;
    bool channel_created_ = false;
    std::mutex process_mutex_;
};

void runFileOnce(const RoundviewConfig& config);

}  // namespace mdc_stitch
