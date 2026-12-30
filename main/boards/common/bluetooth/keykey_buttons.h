#pragma once

#include <cstddef>
#include <cstdint>

constexpr uint8_t kKeyKeyButtonsInputReport = 1;     // HID Report Reference 的输入报告类型
constexpr uint8_t kKeyKeyButtonsReportId = 7;        // L2 单字节方向报告编号（上游 v2.0.96 协议）
constexpr uint8_t kKeyKeyButtonsKeyboardReportId = 1;  // 旧键盘输入报告编号（本地兼容：8 字节报告）
constexpr uint8_t kKeyKeyButtonsInvalid = 0xff;      // 不支持的报告
constexpr uint8_t kKeyKeyButtonsPreviousHid = 0x4b;  // Keyboard PageUp
constexpr uint8_t kKeyKeyButtonsNextHid = 0x4e;      // Keyboard PageDown

/** @brief 判断 KeyKey Mini/Pro 的按键输入报告（L2 单字节或旧键盘报告） */
inline bool KeyKeyButtonsIsButtonReport(uint8_t id, uint8_t type) {
    return type == kKeyKeyButtonsInputReport &&
           (id == kKeyKeyButtonsReportId || id == kKeyKeyButtonsKeyboardReportId);
}

/** @brief 解码 KeyKey 按键报告；0 松开，1 上一页，2 下一页
 *  1 字节方向指令（L2 协议，本地实测部分设备不带 Report ID 前缀）：01 上一页、02 下一页、00 松开
 *  8 字节键盘报告（本地兼容旧 Mini BLE1 / Pro BLE3，Report ID 1）：data[2] = 4B/4E
 */
inline uint8_t KeyKeyButtonsDecode(uint8_t report_id, const uint8_t* data, size_t size) {
    if (!data) {
        return kKeyKeyButtonsInvalid;
    }
    if (size == 1) {
        switch (data[0]) {
            case 0x00:
                return 0;
            case 0x01:
                return 1;
            case 0x02:
                return 2;
            default:
                return kKeyKeyButtonsInvalid;
        }
    }
    if (report_id != kKeyKeyButtonsKeyboardReportId || size != 8) {
        return kKeyKeyButtonsInvalid;
    }
    switch (data[2]) {
        case 0:
            return 0;
        case kKeyKeyButtonsPreviousHid:
            return 1;
        case kKeyKeyButtonsNextHid:
            return 2;
        default:
            return kKeyKeyButtonsInvalid;
    }
}
