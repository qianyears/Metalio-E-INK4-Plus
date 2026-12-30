#pragma once

/** @brief 蓝牙芯片联网升级：查询版本、确认、下载到 SD 卡、写入芯片并重启整机 */
class BtChipUpdate {
public:
    /** @brief 仅在能确认芯片版本低于升级门槛时返回 true */
    static bool IsVersionTooLow(const char* current);

    /** @brief 查询是否正在检查或在线升级蓝牙固件。 */
    static bool IsBusy();

    /**
     * @brief 在后台任务查询新固件，满足版本要求时弹出确认框
     * @return false 表示已有升级在进行或任务创建失败；true 不代表存在新版本
     */
    static bool RequestOnline();

private:
    enum class Stage { Checking, Downloading, Flashing };

    static const char* CheckAndUpgrade(Stage& stage);
    static void UpdateTask(void* argument);
};
