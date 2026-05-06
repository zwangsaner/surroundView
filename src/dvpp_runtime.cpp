#include "mdc_stitch/dvpp_runtime.hpp"

#include <cstring>
#include <iostream>
#include <stdexcept>

namespace mdc_stitch {

void checkAcl(aclError code, const char* expr, const char* file, int line)
{
    if (code != ACL_SUCCESS) {
        std::string message = std::string(file) + ":" + std::to_string(line) + " " + expr +
                              " failed, aclError=" + std::to_string(static_cast<int>(code));
        const char* recent_error = aclGetRecentErrMsg();
        if (recent_error != nullptr && recent_error[0] != '\0') {
            message += ", message=";
            message += recent_error;
        }
        throw std::runtime_error(message);
    }
}

void checkHi(hi_s32 code, const char* expr, const char* file, int line)
{
    if (code != 0) {
        throw std::runtime_error(std::string(file) + ":" + std::to_string(line) + " " + expr +
                                 " failed, hi_s32=" + std::to_string(static_cast<int>(code)));
    }
}

AclDvppRuntime::AclDvppRuntime(const RuntimeConfig& config) : config_(config)
{
    if (config_.manage_acl) {
        const char* acl_config = config_.acl_config_path.empty() ? nullptr : config_.acl_config_path.c_str();
        MDC_STITCH_CHECK_ACL(aclInit(acl_config));
        acl_initialized_ = true;

        MDC_STITCH_CHECK_ACL(aclrtSetDevice(config_.device_id));
        device_set_ = true;

        MDC_STITCH_CHECK_ACL(aclrtCreateContext(&context_, config_.device_id));
        context_created_ = true;
    }

    if (config_.manage_dvpp_sys) {
        MDC_STITCH_CHECK_HI(hi_mpi_sys_init());
        dvpp_initialized_ = true;
    }
}

AclDvppRuntime::~AclDvppRuntime()
{
    if (dvpp_initialized_) {
        const hi_s32 ret = hi_mpi_sys_exit();
        if (ret != 0) {
            std::cerr << "hi_mpi_sys_exit failed, ret=" << ret << '\n';
        }
    }
    if (context_created_) {
        const aclError ret = aclrtDestroyContext(context_);
        if (ret != ACL_SUCCESS) {
            std::cerr << "aclrtDestroyContext failed, ret=" << ret << '\n';
        }
    }
    if (device_set_) {
        const aclError ret = aclrtResetDevice(config_.device_id);
        if (ret != ACL_SUCCESS) {
            std::cerr << "aclrtResetDevice failed, ret=" << ret << '\n';
        }
    }
    if (acl_initialized_) {
        const aclError ret = aclFinalize();
        if (ret != ACL_SUCCESS) {
            std::cerr << "aclFinalize failed, ret=" << ret << '\n';
        }
    }
}

DvppBuffer::DvppBuffer(size_t bytes)
{
    allocate(bytes);
}

DvppBuffer::~DvppBuffer()
{
    reset();
}

DvppBuffer::DvppBuffer(DvppBuffer&& other) noexcept : data_(other.data_), size_(other.size_)
{
    other.data_ = nullptr;
    other.size_ = 0;
}

DvppBuffer& DvppBuffer::operator=(DvppBuffer&& other) noexcept
{
    if (this != &other) {
        reset();
        data_ = other.data_;
        size_ = other.size_;
        other.data_ = nullptr;
        other.size_ = 0;
    }
    return *this;
}

void DvppBuffer::allocate(size_t bytes)
{
    reset();
    if (bytes == 0) {
        return;
    }
    void* ptr = nullptr;
    MDC_STITCH_CHECK_HI(hi_mpi_dvpp_malloc(0, reinterpret_cast<hi_void**>(&ptr), static_cast<hi_u64>(bytes)));
    data_ = ptr;
    size_ = bytes;
}

void DvppBuffer::reset()
{
    if (data_ != nullptr) {
        const hi_s32 ret = hi_mpi_dvpp_free(data_);
        if (ret != 0) {
            std::cerr << "hi_mpi_dvpp_free failed, ret=" << ret << '\n';
        }
        data_ = nullptr;
        size_ = 0;
    }
}

void DvppBuffer::copyFromHost(const void* src, size_t bytes)
{
    if (bytes > size_) {
        throw std::runtime_error("host-to-DVPP copy exceeds destination buffer");
    }
    aclrtRunMode run_mode = ACL_HOST;
    MDC_STITCH_CHECK_ACL(aclrtGetRunMode(&run_mode));
    if (run_mode == ACL_HOST) {
        MDC_STITCH_CHECK_ACL(aclrtMemcpy(data_, size_, src, bytes, ACL_MEMCPY_HOST_TO_DEVICE));
    } else {
        std::memcpy(data_, src, bytes);
    }
}

void DvppBuffer::copyToHost(void* dst, size_t bytes) const
{
    if (bytes > size_) {
        throw std::runtime_error("DVPP-to-host copy exceeds source buffer");
    }
    aclrtRunMode run_mode = ACL_HOST;
    MDC_STITCH_CHECK_ACL(aclrtGetRunMode(&run_mode));
    if (run_mode == ACL_HOST) {
        MDC_STITCH_CHECK_ACL(aclrtMemcpy(dst, bytes, data_, bytes, ACL_MEMCPY_DEVICE_TO_HOST));
    } else {
        std::memcpy(dst, data_, bytes);
    }
}

hi_pixel_format toHiPixelFormat(PixelFormat format)
{
    switch (format) {
        case PixelFormat::Nv12:
            return HI_PIXEL_FORMAT_YUV_SEMIPLANAR_420;
        case PixelFormat::Nv21:
            return HI_PIXEL_FORMAT_YVU_SEMIPLANAR_420;
        case PixelFormat::Rgb888:
            return HI_PIXEL_FORMAT_RGB_888;
        case PixelFormat::Bgr888:
            return HI_PIXEL_FORMAT_BGR_888;
    }
    throw std::runtime_error("unsupported pixel format");
}

hi_vpc_pic_info makePicInfo(void* device_ptr, const ImageShape& shape)
{
    hi_vpc_pic_info pic;
    std::memset(&pic, 0, sizeof(pic));
    pic.picture_address = device_ptr;
    pic.picture_buffer_size = static_cast<hi_u32>(imageBufferSize(shape));
    pic.picture_width = shape.width;
    pic.picture_height = shape.height;
    pic.picture_width_stride = shape.width_stride;
    pic.picture_height_stride = shape.height_stride;
    pic.picture_format = toHiPixelFormat(shape.format);
    return pic;
}

DeviceImage allocateDeviceImage(const ImageShape& shape)
{
    DeviceImage image;
    image.buffer.allocate(static_cast<size_t>(imageBufferSize(shape)));
    image.pic = makePicInfo(image.buffer.data(), shape);
    return image;
}

}  // namespace mdc_stitch
