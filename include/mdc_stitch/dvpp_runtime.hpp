#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <acl/acl.h>
#include <acl/dvpp/hi_dvpp.h>

#include "mdc_stitch/config.hpp"

namespace mdc_stitch {

void checkAcl(aclError code, const char* expr, const char* file, int line);
void checkHi(hi_s32 code, const char* expr, const char* file, int line);

#define MDC_STITCH_CHECK_ACL(expr) ::mdc_stitch::checkAcl((expr), #expr, __FILE__, __LINE__)
#define MDC_STITCH_CHECK_HI(expr) ::mdc_stitch::checkHi((expr), #expr, __FILE__, __LINE__)

class AclDvppRuntime {
public:
    explicit AclDvppRuntime(const RuntimeConfig& config);
    ~AclDvppRuntime();

    AclDvppRuntime(const AclDvppRuntime&) = delete;
    AclDvppRuntime& operator=(const AclDvppRuntime&) = delete;

private:
    RuntimeConfig config_;
    aclrtContext context_ = nullptr;
    bool acl_initialized_ = false;
    bool device_set_ = false;
    bool context_created_ = false;
    bool dvpp_initialized_ = false;
};

class DvppBuffer {
public:
    DvppBuffer() = default;
    explicit DvppBuffer(size_t bytes);
    ~DvppBuffer();

    DvppBuffer(const DvppBuffer&) = delete;
    DvppBuffer& operator=(const DvppBuffer&) = delete;

    DvppBuffer(DvppBuffer&& other) noexcept;
    DvppBuffer& operator=(DvppBuffer&& other) noexcept;

    void allocate(size_t bytes);
    void reset();
    void copyFromHost(const void* src, size_t bytes);
    void copyToHost(void* dst, size_t bytes) const;

    void* data() { return data_; }
    const void* data() const { return data_; }
    size_t size() const { return size_; }
    bool empty() const { return data_ == nullptr || size_ == 0; }

private:
    void* data_ = nullptr;
    size_t size_ = 0;
};

struct DeviceImage {
    DvppBuffer buffer;
    hi_vpc_pic_info pic{};
};

hi_pixel_format toHiPixelFormat(PixelFormat format);
DeviceImage allocateDeviceImage(const ImageShape& shape);
hi_vpc_pic_info makePicInfo(void* device_ptr, const ImageShape& shape);

}  // namespace mdc_stitch
