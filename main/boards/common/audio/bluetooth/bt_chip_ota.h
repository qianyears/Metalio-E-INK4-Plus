#pragma once
#include <functional>

enum class BtChipOtaError {
    None,      // 升级完成并已通知芯片重启
    File,      // 升级包无法读取或格式不对
    Enter,     // 串口被占用，或 AT+OTA=1 失败
    Query,     // 0x01 没有收到就绪的 0x02
    Request,   // 0x03 没有收到 0x04
    Rejected,  // 芯片拒绝升级
    Data,      // 数据帧发送失败
    PageCheck, // 分段 CRC 超时或重传次数用尽
    Verify,    // 0x07 没有收到成功的 0x08
};

/** @brief 返回错误阶段名称，用于日志 */
const char* BtChipOta_ErrorName(BtChipOtaError error);

/**
 * @brief 通过蓝牙串口进入 OTA 模式并发送升级包
 * @param progress 已发送比例回调，0 到 100，在调用线程执行
 * @note 阻塞期间独占蓝牙串口，调用方负责校验升级包和芯片版本
 */
BtChipOtaError BtChipOta_Run(const char* path, const std::function<void(int)>& progress);

/**
 * @brief 开机兜底：发送 0x0B 中止重启（0B 00 01 00 01），让卡在 OTA 模式的芯片清掉升级状态并重启回正常固件
 * @return false 表示串口被占用或发送失败
 * @note 不等待芯片应答；内部等待约 2 秒供芯片重启
 */
bool BtChipOta_SendAbortReboot();
