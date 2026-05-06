#include <acl/acl.h>           // 引入 AscendCL 基础运行时接口，例如 aclInit、aclrtSetDevice、aclrtMemcpy。
#include <acl/dvpp/hi_dvpp.h>  // 引入 DVPP/VPC MPI 接口，例如 hi_mpi_vpc_roundview_stitching。

#include <algorithm>  // 使用 std::fill 填充模拟图像数据。
#include <array>      // 使用 std::array 固定保存 4 路相机输入。
#include <cstddef>    // 使用 size_t。
#include <cstdint>    // 使用 int32_t、uint32_t、uint8_t 等固定宽度整数类型。
#include <cstring>    // 使用 std::memset 清零 C 风格结构体。
#include <exception>  // 使用 std::exception 捕获标准异常。
#include <iostream>   // 使用 std::cout/std::cerr 输出运行结果和错误。
#include <stdexcept>  // 使用 std::runtime_error 抛出接口调用失败。
#include <string>     // 使用 std::string 拼接错误信息。
#include <vector>     // 使用 std::vector 保存 host 侧模拟输入和输出数据。

#define CHECK_ACL(expr) checkAclStatus((expr), #expr, __FILE__, __LINE__)  // 检查 AscendCL 接口返回值，并记录表达式、文件、行号。

#define CHECK_HI(expr) checkHiStatus((expr), #expr, __FILE__, __LINE__)  // 检查 hi_mpi_* 接口返回值，并记录表达式、文件、行号。

inline void checkAclStatus(aclError code, const char *op, const char *file, int line)  // AscendCL 返回值检查函数。
{
  if (code != ACL_SUCCESS)  // AscendCL 约定 ACL_SUCCESS 表示调用成功。
  {
    std::string message = std::string(file) + ":" + std::to_string(line) + " " + op +  // 拼接失败位置和失败表达式。
                          " failed, aclError=" + std::to_string(static_cast<int>(code));  // 拼接 AscendCL 数字错误码。
    const char *recent_error = aclGetRecentErrMsg();  // 获取最近一次 AscendCL 调用失败的详细错误描述。
    if (recent_error != nullptr && recent_error[0] != '\0')  // 如果 AscendCL 提供了详细错误字符串，就附加到异常中。
    {
      message += ", message=";  // 添加错误描述字段名。
      message += recent_error;  // 添加 AscendCL 最近错误描述。
    }
    throw std::runtime_error(message);  // 抛出异常，让外层 catch 统一处理资源清理后的退出码。
  }
}

inline void checkHiStatus(hi_s32 code, const char *op, const char *file, int line)  // hi_mpi_* 返回值检查函数。
{
  if (code != 0)  // hi_mpi_* 系列接口通常约定 0 表示成功，非 0 表示失败。
  {
    throw std::runtime_error(std::string(file) + ":" + std::to_string(line) + " " + op +  // 拼接失败位置和失败表达式。
                             " failed, hi_s32=" + std::to_string(static_cast<int>(code)));  // 拼接 hi_s32 数字错误码。
  }
}

int main()  // 示例程序入口。
{
  constexpr int32_t device_id = 0;  // 使用 0 号 Ascend 设备，按实际环境可修改。
  constexpr hi_vpc_chn channel = static_cast<hi_vpc_chn>(0);  // 使用 0 号 VPC 通道，按实际业务可换成其它空闲通道。
  constexpr uint32_t width = 640;  // 模拟输入图像宽度。
  constexpr uint32_t height = 360;  // 模拟输入图像高度。
  constexpr uint32_t output_width = 640;  // 模拟拼接输出图像宽度。
  constexpr uint32_t output_height = 360;  // 模拟拼接输出图像高度。
  constexpr size_t frame_bytes = static_cast<size_t>(width) * height * 3 / 2;  // NV12 一帧大小：Y 平面 width*height，加 UV 半高交织平面。
  constexpr size_t output_bytes = static_cast<size_t>(output_width) * output_height * 3 / 2;  // 输出 NV12 一帧大小。
  constexpr int32_t submit_timeout_ms = -1;  // 提交环视拼接任务时使用阻塞方式。
  constexpr int32_t wait_timeout_ms = -1;  // 等待环视拼接任务结果时使用阻塞方式。

  bool acl_inited = false;  // 标记 aclInit 是否成功，避免失败路径误调用 aclFinalize。
  bool device_set = false;  // 标记 aclrtSetDevice 是否成功，避免失败路径误 reset device。
  bool context_created = false;  // 标记 aclrtCreateContext 是否成功，避免失败路径误 destroy context。
  bool sys_inited = false;  // 标记 hi_mpi_sys_init 是否成功，避免失败路径误 hi_mpi_sys_exit。
  bool channel_created = false;  // 标记 VPC 通道是否创建成功，避免失败路径误 destroy channel。
  aclrtContext context = nullptr;  // 保存 AscendCL runtime context 句柄。
  std::array<void *, 4> source_buffers{};  // 保存 4 路输入图像在 DVPP/device 内存中的地址。
  void *output_buffer = nullptr;  // 保存输出图像在 DVPP/device 内存中的地址。
  void *table_buffer = nullptr;  // 保存 mock IPM 拼接表在 DVPP/device 内存中的地址。
  int exit_code = 0;  // 程序退出码，成功为 0，失败时在 catch 中改为 1。

  try  // 主流程使用异常处理，失败后统一进入 catch，再执行下方清理逻辑。
  {
    CHECK_ACL(aclInit(nullptr));  // 初始化 AscendCL，nullptr 表示不传入 acl 配置文件。
    acl_inited = true;  // 记录 AscendCL 已初始化。
    CHECK_ACL(aclrtSetDevice(device_id));  // 绑定当前线程使用的 Ascend 设备。
    device_set = true;  // 记录设备已设置。
    CHECK_ACL(aclrtCreateContext(&context, device_id));  // 为指定设备创建 runtime context。
    context_created = true;  // 记录 context 已创建。
    CHECK_HI(hi_mpi_sys_init());  // 初始化 DVPP MPI 系统资源。
    sys_inited = true;  // 记录 DVPP MPI 系统已初始化。

    hi_vpc_chn_attr channel_attr;  // 定义 VPC 通道属性结构体。
    std::memset(&channel_attr, 0, sizeof(channel_attr));  // 清零结构体，避免未初始化字段影响接口行为。
    channel_attr.attr = 8;  // 设置通道队列深度/属性值；这里沿用项目默认值 8。
    CHECK_HI(hi_mpi_vpc_create_chn(channel, &channel_attr));  // 创建 VPC 通道，后续环视拼接任务下发到该通道。
    channel_created = true;  // 记录 VPC 通道已创建。

    std::array<std::vector<uint8_t>, 4> host_sources;  // host 侧保存 4 路模拟 NV12 输入帧。
    for (size_t i = 0; i < host_sources.size(); ++i)  // 逐路构造 front/right/rear/left 四张模拟输入图。
    {
      host_sources[i].resize(frame_bytes);  // 为当前输入帧分配 host 内存。
      const uint8_t y = static_cast<uint8_t>(40 + i * 45);  // 为不同路相机设置不同亮度，方便区分 mock 数据。
      std::fill(host_sources[i].begin(), host_sources[i].begin() + width * height, y);  // 填充 NV12 的 Y 平面。
      std::fill(host_sources[i].begin() + width * height, host_sources[i].end(), 128);  // 填充 NV12 的 UV 平面为中性颜色。

      CHECK_HI(hi_mpi_dvpp_malloc(0, reinterpret_cast<hi_void **>(&source_buffers[i]), frame_bytes));  // 为当前输入帧申请 DVPP/device 内存。
      CHECK_ACL(aclrtMemcpy(source_buffers[i],  // 目标地址：当前输入帧的 DVPP/device 内存。
                            frame_bytes,  // 目标缓冲区大小。
                            host_sources[i].data(),  // 源地址：host 侧模拟输入数据。
                            frame_bytes,  // 拷贝字节数。
                            ACL_MEMCPY_HOST_TO_DEVICE));  // 拷贝方向：host 到 device。
    }

    CHECK_HI(hi_mpi_dvpp_malloc(0, reinterpret_cast<hi_void **>(&output_buffer), output_bytes));  // 为拼接输出帧申请 DVPP/device 内存。

    std::vector<hi_stiching_ipm_table> host_ipm_table(static_cast<size_t>(output_width) * output_height);  // 创建 zero-filled mock IPM 表。
    CHECK_HI(hi_mpi_dvpp_malloc(0,  // 为 mock IPM 表申请 DVPP/device 内存。
                                reinterpret_cast<hi_void **>(&table_buffer),  // 输出参数：保存 device 表地址。
                                host_ipm_table.size() * sizeof(hi_stiching_ipm_table)));  // 申请字节数等于表项数量乘单个表项大小。
    CHECK_ACL(aclrtMemcpy(table_buffer,  // 目标地址：device 侧 IPM 表。
                          host_ipm_table.size() * sizeof(hi_stiching_ipm_table),  // 目标缓冲区大小。
                          host_ipm_table.data(),  // 源地址：host 侧 zero-filled IPM 表。
                          host_ipm_table.size() * sizeof(hi_stiching_ipm_table),  // 拷贝字节数。
                          ACL_MEMCPY_HOST_TO_DEVICE));  // 拷贝方向：host 到 device。

    hi_roundview_stitching_param stitch_param;  // 定义环视拼接全局参数结构体。
    std::memset(&stitch_param, 0, sizeof(stitch_param));  // 清零结构体，确保未显式配置字段为默认值。
    stitch_param.stitch_table_type = HI_STITCHING_TABLE_IPM;  // 指定当前使用 IPM 类型拼接表。
    stitch_param.mini_order = HI_MINI_ORDER_1;  // 指定非 16 路小型化排列，表项数量按输出像素数量设置。
    stitch_param.gain_conf.gain_type = GAIN_NONE;  // 关闭增益补偿，mock 测试只验证接口调用链路。
    stitch_param.imp_conf.src_pic_width = width;  // 设置单路输入图像宽度。
    stitch_param.imp_conf.src_pic_height = height;  // 设置单路输入图像高度。
    stitch_param.imp_conf.dest_pic_width = output_width;  // 设置拼接输出图像宽度。
    stitch_param.imp_conf.dest_pic_height = output_height;  // 设置拼接输出图像高度。
    stitch_param.imp_conf.ipm_table_len = static_cast<hi_u32>(host_ipm_table.size());  // 设置 IPM 表项数量。
    stitch_param.imp_conf.ipm_table_address = reinterpret_cast<hi_stiching_ipm_table *>(table_buffer);  // 设置 device 侧 IPM 表地址。
    CHECK_HI(hi_mpi_vpc_set_roundview_stitching_param(channel, &stitch_param));  // 将环视拼接参数设置到指定 VPC 通道。

    std::array<hi_vpc_pic_info, 4> source_pics;  // 定义 4 路输入图片描述结构体。
    for (size_t i = 0; i < source_pics.size(); ++i)  // 逐路填写输入图片描述。
    {
      std::memset(&source_pics[i], 0, sizeof(source_pics[i]));  // 清零当前输入图片描述结构体。
      source_pics[i].picture_address = source_buffers[i];  // 设置当前输入图像 device 地址。
      source_pics[i].picture_buffer_size = static_cast<hi_u32>(frame_bytes);  // 设置当前输入图像 buffer 字节数。
      source_pics[i].picture_width = width;  // 设置当前输入图像有效宽度。
      source_pics[i].picture_height = height;  // 设置当前输入图像有效高度。
      source_pics[i].picture_width_stride = width;  // 设置当前输入图像宽 stride；mock 数据无额外对齐 padding。
      source_pics[i].picture_height_stride = height;  // 设置当前输入图像高 stride；mock 数据无额外对齐 padding。
      source_pics[i].picture_format = HI_PIXEL_FORMAT_YUV_SEMIPLANAR_420;  // 设置当前输入格式为 NV12/YUV420SP。
    }

    hi_vpc_pic_info output_pic;  // 定义输出图片描述结构体。
    std::memset(&output_pic, 0, sizeof(output_pic));  // 清零输出图片描述结构体。
    output_pic.picture_address = output_buffer;  // 设置输出图像 device 地址。
    output_pic.picture_buffer_size = static_cast<hi_u32>(output_bytes);  // 设置输出图像 buffer 字节数。
    output_pic.picture_width = output_width;  // 设置输出图像有效宽度。
    output_pic.picture_height = output_height;  // 设置输出图像有效高度。
    output_pic.picture_width_stride = output_width;  // 设置输出图像宽 stride；mock 输出无额外对齐 padding。
    output_pic.picture_height_stride = output_height;  // 设置输出图像高 stride；mock 输出无额外对齐 padding。
    output_pic.picture_format = HI_PIXEL_FORMAT_YUV_SEMIPLANAR_420;  // 设置输出格式为 NV12/YUV420SP。

    hi_roundview_stitching_pic_param pic_param;  // 定义本次环视拼接任务的输入输出图片参数。
    std::memset(&pic_param, 0, sizeof(pic_param));  // 清零任务图片参数结构体。
    pic_param.count = static_cast<hi_u32>(source_pics.size());  // 设置输入图片数量；环视拼接接口要求 4 路输入。
    pic_param.source_pic = source_pics.data();  // 设置 4 路输入图片描述数组地址。
    pic_param.dest_pic = &output_pic;  // 设置输出图片描述地址。

    hi_u32 task_id = 0;  // 保存 VPC 为本次任务分配的任务 ID。
    CHECK_HI(hi_mpi_vpc_roundview_stitching(channel, &pic_param, &task_id, submit_timeout_ms));  // 下发环视拼接任务。
    CHECK_HI(hi_mpi_vpc_get_process_result(channel, task_id, wait_timeout_ms));  // 等待指定任务处理完成。

    std::vector<uint8_t> host_output(output_bytes);  // host 侧输出缓冲区，用于把 device 输出拷回 CPU 内存。
    CHECK_ACL(aclrtMemcpy(host_output.data(),  // 目标地址：host 输出缓冲区。
                          host_output.size(),  // 目标缓冲区大小。
                          output_buffer,  // 源地址：device 输出图像缓冲区。
                          output_bytes,  // 拷贝字节数。
                          ACL_MEMCPY_DEVICE_TO_HOST));  // 拷贝方向：device 到 host。

    std::cout << "direct roundview mock call finished, task_id=" << task_id  // 打印任务 ID，表示调用链路走通。
              << ", output_bytes=" << host_output.size() << '\n';  // 打印拷回 host 的输出字节数。
  }
  catch (const std::exception &ex)  // 捕获上面 CHECK_* 抛出的异常。
  {
    std::cerr << "direct roundview mock call failed: " << ex.what() << '\n';  // 打印包含文件、行号、表达式和错误码的错误信息。
    exit_code = 1;  // 标记程序失败退出。
  }

  if (table_buffer != nullptr)  // 如果 IPM 表 device 内存申请成功，则需要释放。
  {
    hi_mpi_dvpp_free(table_buffer);  // 释放 IPM 表 DVPP/device 内存。
  }
  if (output_buffer != nullptr)  // 如果输出帧 device 内存申请成功，则需要释放。
  {
    hi_mpi_dvpp_free(output_buffer);  // 释放输出帧 DVPP/device 内存。
  }
  for (void *ptr : source_buffers)  // 遍历 4 路输入帧 device 内存地址。
  {
    if (ptr != nullptr)  // 如果当前输入帧 device 内存申请成功，则需要释放。
    {
      hi_mpi_dvpp_free(ptr);  // 释放当前输入帧 DVPP/device 内存。
    }
  }
  if (channel_created)  // 如果 VPC 通道创建成功，则需要销毁。
  {
    hi_mpi_vpc_destroy_chn(channel);  // 销毁 VPC 通道。
  }
  if (sys_inited)  // 如果 DVPP MPI 系统初始化成功，则需要退出。
  {
    hi_mpi_sys_exit();  // 释放 DVPP MPI 系统资源。
  }
  if (context_created)  // 如果 runtime context 创建成功，则需要销毁。
  {
    aclrtDestroyContext(context);  // 销毁 AscendCL runtime context。
  }
  if (device_set)  // 如果设置过 Ascend 设备，则需要 reset。
  {
    aclrtResetDevice(device_id);  // 重置当前 Ascend 设备。
  }
  if (acl_inited)  // 如果 AscendCL 初始化成功，则需要 finalize。
  {
    aclFinalize();  // 结束 AscendCL，释放 AscendCL 全局资源。
  }

  return exit_code;  // 返回最终退出码。
}
