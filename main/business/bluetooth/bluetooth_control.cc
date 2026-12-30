#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <strings.h>
#include <utility>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "bluetooth_control.h"
#include "bluetooth_devices_store.h"
#include "assets/lang_bluetooth.h"
#include "assets/lang_config.h"
#include "assets/lang_screen.h"
#include "boards/common/audio/bluetooth/bluetooth_audio.h"
#include "boards/common/audio/bluetooth/simple_uart.hpp"
#include "boards/common/power/power_hw.h"
#include "boards/common/storage/sd_access.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/audio/audio_runtime.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "sysmgmt/tasks/task_executor.h"

static constexpr const char* TAG = "BluetoothControl";
static constexpr int64_t kUpgradeStallUs = 60 * 1000000LL; // 进度长时间不变时解除输入锁定
static constexpr int64_t kUpgradeDoneUs = 3 * 1000000LL; // 100% 显示时长
enum class BtActivity { Idle, Command, Standby };

static std::atomic<BtMode> s_mode{BtMode::kMode1};
static int64_t s_connect_deadline_us = 0;
static std::atomic<BtActivity> s_activity{BtActivity::Idle};
static std::atomic<bool> s_view_active{false};
static bool s_sco_up = false;
static uint32_t s_voice_clients = 0;
static std::condition_variable s_reply;
static uint32_t s_fact_revision = 0;
static std::atomic<int64_t> s_receive_until_us{0};
static std::mutex s_mutex;
static BluetoothControlSnapshot s_snapshot{1};
static std::string s_rx_buffer;
static bool s_rx_overflow_reported = false;
static BtDevice s_target;
static bool audio_power_held = false;
static int64_t s_upgrade_until_us = 0;
static bool s_upgrade = false; // 模式 3 用于手机升级，沿用该模式的音频电源需求
static bool s_leave_pending = false; // 命令执行期间离页，由当前任务收尾

static void SetStatusLocked(const char* text) {
    std::snprintf(s_snapshot.status, sizeof(s_snapshot.status), "%s", text ? text : "");
    ++s_snapshot.status_revision;
    ++s_snapshot.revision;
}

static void SetStatus(const char* text) {
    std::lock_guard<std::mutex> lock(s_mutex);
    SetStatusLocked(text);
}

static void SetAudioPowerLocked(bool enabled) {
    if (audio_power_held == enabled || (enabled && s_activity == BtActivity::Standby)) {
        return;
    }
    if (enabled) {
        PowerPolicy::GetInstance().Acquire(PowerNeed::BtAudio);
    } else {
        PowerPolicy::GetInstance().Release(PowerNeed::BtAudio);
    }
    audio_power_held = enabled;
}

static bool UpgradeInProgressLocked() {
    return s_upgrade_until_us && s_snapshot.upgrade_percent < 100;
}

static void ClearUpgradeProgressLocked() {
    s_upgrade_until_us = 0;
    s_snapshot.upgrade_percent = -1;
}

static void SetUpgradeLocked(bool enabled) {
    if (s_upgrade != enabled) {
        s_upgrade = enabled;
        ClearUpgradeProgressLocked();
        ++s_snapshot.revision;
    }
}

static void ResetLinkLocked() {
    s_snapshot.connection = ConnState::kIdle;
    s_sco_up = false;
    s_voice_clients = 0;
    SetAudioPowerLocked(s_mode == BtMode::kMode3);
    s_reply.notify_all();
}

bool BluetoothPauseForStandby() {
    if (!BluetoothAudio_SharesGpioUart()) {
        return true;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    BtActivity idle = BtActivity::Idle;
    if (s_upgrade || s_voice_clients || (audio_power_held && s_mode != BtMode::kMode3) ||
        !s_activity.compare_exchange_strong(idle, BtActivity::Standby)) {
        return false;
    }
    SetAudioPowerLocked(false);
    return true;
}

void BluetoothResumeAfterStandby() {
    std::lock_guard<std::mutex> lock(s_mutex);
    BtActivity paused = BtActivity::Standby;
    if (s_activity.compare_exchange_strong(paused, BtActivity::Idle)) {
        SetAudioPowerLocked(s_mode == BtMode::kMode3);
    }
}

static void QueueDevicesLocked(BtDeviceAction action, BtDevice device, unsigned generation) try {
    if (!TaskExecutor::Schedule([action, device, generation] {
        std::vector<BtDevice> devices;
        bool ok = false;
        try {
            ok = BluetoothUpdateDevices(action, device, generation, devices);
        } catch (const std::bad_alloc&) {
            ESP_LOGE(TAG, "operation=devices result=no_memory");
        }
        std::lock_guard<std::mutex> lock(s_mutex);
        if (generation != SdAccessMountGeneration()) {
            return;
        }
        if (!ok) {
            SetStatusLocked(LangString_BT_DEVICES_SAVE_FAILED);
            return;
        }
        if (action == BtDeviceAction::Remove && s_snapshot.connection == ConnState::kIdle &&
            strcasecmp(s_target.address, device.address) == 0) {
            s_target = {};
        }
        s_snapshot.saved = std::move(devices);
        ++s_snapshot.saved_revision;
        ++s_snapshot.revision;
    }, TaskDomain::Storage)) {
        ESP_LOGE(TAG, "operation=devices stage=submit result=rejected");
        SetStatusLocked(LangString_COMMON_MEMORY_RETRY);
    }
} catch (const std::bad_alloc&) {
    ESP_LOGE(TAG, "operation=devices stage=submit result=no_memory");
    SetStatusLocked(LangString_COMMON_MEMORY_RETRY);
}

void BluetoothLoadDevices() {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_snapshot.saved.clear();
    ++s_snapshot.saved_revision;
    ++s_snapshot.revision;
    QueueDevicesLocked(BtDeviceAction::Load, {}, SdAccessMountGeneration());
}

static void Bluetooth_trim_line(std::string& line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
        line.pop_back();
    }
    size_t start = 0;
    while (start < line.size() && line[start] == ' ') {
        ++start;
    }
    if (start > 0) {
        line = line.substr(start);
    }
}

static bool ParseDevice(const std::string& line, BtDevice& device) {
    if (line.rfind("AT+BT:", 0) != 0) {
        return false;
    }
    const char* address = line.c_str() + 6;
    if (std::strspn(address, "0123456789abcdefABCDEF") < kAddrHexLen) {
        return false;
    }
    std::memcpy(device.address, address, kAddrHexLen);
    const char* name = address + kAddrHexLen;
    std::memcpy(device.name, name, SdUtf8PrefixLength(name, sizeof(device.name) - 1));
    return true;
}

static bool Send(const char* command, const char* stage) {
    if (!SimpleUart::getInstance().isInitialized()) {
        ESP_LOGW(TAG, "operation=command stage=%s result=uart_unavailable", stage);
        SetStatus(LangString_BT_UART_NOT_INIT);
        return false;
    }
    if (SimpleUart::getInstance().sendString(command)) {
        return true;
    }
    ESP_LOGW(TAG, "operation=command stage=%s result=send_failed", stage);
    SetStatus(LangString_BT_COMMAND_FAILED);
    return false;
}

static const char* ModeStatus(BtMode mode, bool confirmed) {
    switch (mode) {
        case BtMode::kMode1: return confirmed ? LangString_BT_MODE1_SET : LangString_BT_SWITCH_MODE1;
        case BtMode::kMode2: return confirmed ? LangString_BT_MODE2_SET : LangString_BT_SWITCH_MODE2;
        case BtMode::kMode3: return confirmed ? LangString_BT_MODE3_SET : LangString_BT_SWITCH_MODE3;
        case BtMode::kMode5: return confirmed ? LangString_BT_MODE5_SET : LangString_BT_SWITCH_MODE5;
        default: return nullptr;
    }
}

static void ApplyMode(BtMode mode, bool leaving = false) {
    const bool upgrade = mode == BtMode::kUpgrade;
    const auto target = upgrade ? BtMode::kMode3 : mode;
    bool wait_ack;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (!leaving && UpgradeInProgressLocked()) {
            SetStatusLocked(LangString_BT_BUSY);
            return;
        }
        wait_ack = upgrade || s_upgrade;
        if (target == BtMode::kMode3) {
            // 升级和接收共用模式 3，已确认时只切换用途。
            SetUpgradeLocked(upgrade);
            if (wait_ack && s_mode == target) {
                return;
            }
            SetAudioPowerLocked(true);
        }
        if (!upgrade) {
            SetStatusLocked(ModeStatus(mode, false));
        }
    }
    const auto err = BluetoothAudio_SendMode(static_cast<unsigned>(target), wait_ack);
    if (err == ESP_OK) {
        return;
    }
    ESP_LOGW(TAG, "operation=set_mode mode=%u code=%d", unsigned(target), int(err));
    std::lock_guard<std::mutex> lock(s_mutex);
    SetStatusLocked(err == ESP_ERR_INVALID_STATE ? LangString_BT_UART_NOT_INIT : LangString_BT_COMMAND_FAILED);
    if (upgrade || leaving) {
        SetUpgradeLocked(false);
    }
    SetAudioPowerLocked(s_mode == BtMode::kMode3 || s_voice_clients != 0);
}

template <typename Command>
static bool SubmitCommand(Command command, TaskDomain domain = TaskDomain::Network) try {
    BtActivity idle = BtActivity::Idle;
    if (!s_activity.compare_exchange_strong(idle, BtActivity::Command)) {
        if (idle == BtActivity::Command) {
            SetStatus(LangString_BT_BUSY);
        }
        return false;
    }
    if (TaskExecutor::Schedule([command = std::move(command)] {
        PowerNeedHold hold(PowerNeed::StandbyInhibit);
        struct BusyGuard {
            ~BusyGuard() {
                std::unique_lock<std::mutex> lock(s_mutex);
                if (s_leave_pending && s_upgrade) {
                    lock.unlock();
                    ApplyMode(BtMode::kMode1, true);
                    lock.lock();
                }
                s_leave_pending = false;
                s_receive_until_us.store(esp_timer_get_time() + 3000000);
                s_activity.store(BtActivity::Idle, std::memory_order_release);
                ++s_snapshot.revision;
            }
        } guard;
        try {
            command();
        } catch (const std::bad_alloc&) {
            SetStatus(LangString_COMMON_MEMORY_RETRY);
            ESP_LOGE(TAG, "operation=command stage=execute result=no_memory");
        }
    }, domain)) {
        return true;
    }
    s_activity.store(BtActivity::Idle, std::memory_order_release);
    SetStatus(LangString_COMMON_MEMORY_RETRY);
    ESP_LOGW(TAG, "operation=command stage=submit result=rejected");
    return false;
} catch (const std::bad_alloc&) {
    s_activity.store(BtActivity::Idle, std::memory_order_release);
    SetStatus(LangString_COMMON_MEMORY_RETRY);
    ESP_LOGE(TAG, "operation=command stage=submit result=no_memory");
    return false;
}

void BluetoothLeaveControlPage() {
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_view_active = false;
        s_leave_pending = s_activity == BtActivity::Command;
        if (s_leave_pending || !s_upgrade) {
            return;
        }
    }
    auto restore = [] { ApplyMode(BtMode::kMode1, true); };
    if (!SubmitCommand(restore) && !SubmitCommand(restore, TaskDomain::NetworkIo)) {
        std::lock_guard<std::mutex> lock(s_mutex);
        SetUpgradeLocked(false);
    }
}

bool Bluetooth_send_hid_shortcut(const char* shortcut) try {
    if (!shortcut || std::strlen(shortcut) > 32 || std::strpbrk(shortcut, "\r\n")) {
        return false;
    }
    const bool releasing = strcmp(shortcut, "ALT,UP") == 0 || strcmp(shortcut, "RELEASE") == 0;
    // 释放指令不得被模式切换或复位的忙标记拦截。
    if (!releasing) {
        if (s_activity != BtActivity::Idle) {
            return false;
        }
        if (s_mode != BtMode::kMode5) {
            SetStatus(LangString_BT_HID_NEED_MODE5);
            return false;
        }
    }
    auto& uart = SimpleUart::getInstance();
    if (!uart.isInitialized()) {
        SetStatus(LangString_BT_UART_NOT_INIT);
        return false;
    }
    // 仅由固定按钮传入键名及按下、释放动作。
    const std::string command = std::string("AT+SHORTCUT=") + shortcut + "\r";
    SetStatus(LangString_BT_HID_WAITING);
    if (!uart.sendString(command)) {
        SetStatus(LangString_BT_HID_SEND_FAILED);
        ESP_LOGW(TAG, "HID shortcut TX failed");
        return false;
    }
    return true;
} catch (const std::bad_alloc&) {
    SetStatus(LangString_COMMON_MEMORY_RETRY);
    ESP_LOGE(TAG, "operation=shortcut stage=allocate result=no_memory");
    return false;
}

bool Bluetooth_query_name() {
    return Send("AT+GLBN=1\r\n", "query_name");
}

static void ConfirmModeLocked(BtMode mode, const char* status) {
    if (mode != BtMode::kMode3) {
        SetUpgradeLocked(false);
    }
    if (s_mode.exchange(mode) != mode || mode != BtMode::kMode2) {
        s_snapshot.scanning = false;
        ResetLinkLocked();
    }
    SetStatusLocked(s_upgrade ? nullptr : status);
}

static void ApplyVoicePath(uint32_t bit, bool need_mic);

static void HandleLineLocked(const std::string& raw_line) {
    std::string line = raw_line;
    Bluetooth_trim_line(line);
    if (line.empty()) {
        return;
    }

    if (line == "AT+SHORTCUT=OK") {
        SetStatusLocked(LangString_BT_HID_SUBMITTED);
        return;
    }
    if (line == "AT+SHORTCUT=ERR") {
        SetStatusLocked(LangString_BT_HID_INVALID);
        return;
    }
    if (line == "AT+SHORTCUT=DISCONNECTED") {
        SetStatusLocked(LangString_BT_HID_DISCONNECTED);
        return;
    }

    constexpr const char* kNamePrefix = "AT+LOCAL_NAME=";
    if (line.rfind(kNamePrefix, 0) == 0) {
        const std::string name = line.substr(strlen(kNamePrefix));
        // 改名响应可能回显整个设置命令；重启后的查询结果才是名称。
        if (!name.empty() && name.size() <= 63 && name.rfind("AT+SLBN=", 0) != 0 &&
            name.find_first_of("\r\n") == std::string::npos) {
            std::snprintf(s_snapshot.name, sizeof(s_snapshot.name), "%s", name.c_str());
            ++s_snapshot.revision;
        }
        return;
    }

    constexpr char kUpdatePrefix[] = "AT+UPDATE=";
    constexpr size_t prefix_len = sizeof(kUpdatePrefix) - 1;
    if (s_upgrade && s_mode == BtMode::kMode3 && line.size() <= prefix_len + 3 &&
        line.rfind(kUpdatePrefix, 0) == 0) {
        unsigned percent;
        const char* end = line.data() + line.size();
        const auto [next, error] = std::from_chars(line.data() + prefix_len, end, percent);
        if (error == std::errc{} && next == end && percent <= 100 && s_snapshot.upgrade_percent != int(percent)) {
            s_snapshot.upgrade_percent = int(percent);
            s_upgrade_until_us = esp_timer_get_time() + (percent == 100 ? kUpgradeDoneUs : kUpgradeStallUs);
            ++s_snapshot.revision;
        }
        return;
    }

    BtDevice dev{};
    if (s_mode == BtMode::kMode2 && ParseDevice(line, dev)) {
        auto& devices = s_snapshot.devices;
        const auto found = std::find_if(devices.begin(), devices.end(), [&](const auto& item) {
            return strcasecmp(item.address, dev.address) == 0;
        });
        if (found != devices.end()) {
            if (std::strcmp(found->name, dev.name) == 0) {
                return;
            }
            *found = dev;
        } else if (devices.size() < 64) {
            devices.push_back(dev);
        } else {
            return;
        }
        ++s_snapshot.devices_revision;
        ++s_snapshot.revision;
        return;
    }
    if (line.rfind("AT+", 0) == 0) {
        return;
    }
    const auto mode = static_cast<BtMode>(BluetoothAudio_ParseMode(line.c_str()));
    if (const char* status = ModeStatus(mode, true)) {
        ConfirmModeLocked(mode, status);
        return;
    }
    const bool disconnected = line == "REMOTE DISCON" || line == "DISCONNECTED" || line == "DISCONNECT";
    if (s_upgrade && (disconnected || line == "ERROR" || line == "FAIL")) {
        if (UpgradeInProgressLocked()) {
            ESP_LOGW(TAG, "operation=phone_upgrade result=interrupted percent=%d", s_snapshot.upgrade_percent);
            SetStatusLocked(LangString_UPGRADE_FAILED);
        }
        // 超时去重只在本次连接内有效，完成后的断开保留 100% 提示。
        if (s_snapshot.upgrade_percent != 100) {
            ClearUpgradeProgressLocked();
        }
        return;
    }
    if (s_mode != BtMode::kMode2) {
        return;
    }
    if (line == "INQUIRING START") {
        s_snapshot.scanning = true;
        SetStatusLocked(LangString_BT_SCANNING);
        return;
    }
    if (line == "INQ COMPLETE") {
        s_snapshot.scanning = false;
        ++s_snapshot.devices_revision;
        char status[64];
        snprintf(status, sizeof(status), LangString_BT_SCAN_DONE_FMT, static_cast<int>(s_snapshot.devices.size()));
        SetStatusLocked(status);
        return;
    }

    if (line == "FACT SUCCESS") {
        ++s_fact_revision;
        s_target = {};
        ResetLinkLocked();
        SetStatusLocked(LangString_SETTINGS_NOT_CONNECTED);
    } else if (disconnected) {
        ResetLinkLocked();
        SetStatusLocked(LangString_SETTINGS_NOT_CONNECTED);
    } else if (line == "CONNECT SUCCESS" && s_snapshot.connection == ConnState::kConnecting) {
        s_snapshot.connection = ConnState::kConnected;
        SetStatusLocked(LangString_BT_CONNECT_OK);
        QueueDevicesLocked(BtDeviceAction::Remember, s_target, SdAccessMountGeneration());
    } else if (line == "CONNECT TIMEOUT" && s_snapshot.connection == ConnState::kConnecting) {
        ResetLinkLocked();
        SetStatusLocked(LangString_BT_CONNECT_TIMEOUT);
    } else if (s_snapshot.connection == ConnState::kConnected && (line == "SETUP SCO" || line == "DISC SCO")) {
        s_sco_up = line == "SETUP SCO";
        if (s_sco_up && !s_voice_clients) {
            // 延迟清理不释放新会话的麦克风占用。
            if (!TaskExecutor::Schedule([] { ApplyVoicePath(0, false); },
                                        TaskDomain::Audio)) {
                ESP_LOGW(TAG, "operation=late_sco stage=submit result=rejected");
            }
        } else if (!s_sco_up) {
            s_voice_clients = 0;
            SetAudioPowerLocked(false);
        }
        SetStatusLocked(s_sco_up ? LangString_BT_CALL_MODE_SCO : LangString_BT_MUSIC_MODE_SCO);
        s_reply.notify_all();
    }
}

static void OnUartData(const std::vector<uint8_t>& data) {
    if (data.empty() || (!s_view_active && s_activity == BtActivity::Idle && s_mode != BtMode::kMode2 &&
                         s_mode != BtMode::kMode3 && esp_timer_get_time() >= s_receive_until_us.load() &&
                         BluetoothAudio_GetState() != BluetoothAudioState::Initializing)) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_rx_buffer.size() + data.size() > 2048) {
            s_rx_buffer.clear();
            if (!s_rx_overflow_reported) {
                s_rx_overflow_reported = true;
                ESP_LOGW(TAG, "operation=receive result=discard_overflow");
            }
            return;
        }
        s_rx_buffer.append(data.begin(), data.end());
        size_t consumed = 0;
        for (;;) {
            const auto end = s_rx_buffer.find('\n', consumed);
            if (end == std::string::npos) {
                break;
            }
            HandleLineLocked(s_rx_buffer.substr(consumed, end - consumed));
            consumed = end + 1;
        }
        s_rx_buffer.erase(0, consumed);
    }
}

void BluetoothStartControl() {
    const bool active = s_view_active.exchange(true);
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_rx_overflow_reported = false;
        if (!active && s_activity == BtActivity::Idle && s_mode != BtMode::kMode2) {
            s_rx_buffer.clear();
        }
    }
    SimpleUart::getInstance().registerCallback(OnUartData);
}

bool BluetoothReadControl(BluetoothControlSnapshot& snapshot) {
    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_snapshot.connection == ConnState::kConnecting && esp_timer_get_time() >= s_connect_deadline_us) {
        ESP_LOGW(TAG, "operation=connect result=no_reply");
        ResetLinkLocked();
        SetStatusLocked(LangString_BT_CONNECT_TIMEOUT);
    }
    if (s_upgrade_until_us && esp_timer_get_time() >= s_upgrade_until_us) {
        if (UpgradeInProgressLocked()) {
            ESP_LOGW(TAG, "operation=phone_upgrade result=stalled percent=%d", s_snapshot.upgrade_percent);
            SetStatusLocked(LangString_BT_UPGRADE_TIMEOUT);
        } else {
            ++s_snapshot.revision;
        }
        // 保留最后一次上报，重复帧不能让超时或已完成的弹窗重新锁屏。
        s_upgrade_until_us = 0;
    }
    if (snapshot.revision == s_snapshot.revision) {
        return false;
    }
    if (snapshot.devices_revision != s_snapshot.devices_revision) {
        snapshot.devices = s_snapshot.devices;
    }
    if (snapshot.saved_revision != s_snapshot.saved_revision) {
        snapshot.saved = s_snapshot.saved;
        snapshot.saved_revision = s_snapshot.saved_revision;
    }
    snapshot.devices_revision = s_snapshot.devices_revision;
    snapshot.status_revision = s_snapshot.status_revision;
    std::memcpy(snapshot.status, s_snapshot.status, sizeof(snapshot.status));
    std::memcpy(snapshot.name, s_snapshot.name, sizeof(snapshot.name));
    std::memcpy(snapshot.last_address, s_target.address, sizeof(snapshot.last_address));
    snapshot.connection = s_snapshot.connection;
    snapshot.scanning = s_snapshot.scanning;
    snapshot.upgrade_percent = s_upgrade_until_us ? s_snapshot.upgrade_percent : -1;
    snapshot.revision = s_snapshot.revision;
    return true;
}

BtMode BluetoothCurrentMode() {
    std::lock_guard<std::mutex> lock(s_mutex);
    const auto mode = s_mode.load();
    return mode == BtMode::kMode3 && s_upgrade ? BtMode::kUpgrade : mode;
}

bool BluetoothCommandsBusy() { return s_activity == BtActivity::Command; }

bool Bluetooth_send_mode_command(BtMode mode) {
    if (mode != BtMode::kUpgrade && !ModeStatus(mode, false)) {
        return false;
    }
    return SubmitCommand([mode] { ApplyMode(mode); });
}

bool BluetoothScanDevices() {
    if (BluetoothCurrentMode() != BtMode::kMode2) {
        SetStatus(LangString_BT_NEED_MODE2);
        return false;
    }
    return SubmitCommand([] {
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_snapshot.scanning = true;
            s_snapshot.devices.clear();
            ++s_snapshot.devices_revision;
        }
        SetStatus(LangString_BT_SCAN_START);
        if (!Send("AT+INQUIRING\r\n", "scan")) {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_snapshot.scanning = false;
            ++s_snapshot.devices_revision;
            ++s_snapshot.revision;
        }
    });
}

static bool EndLink(bool forget) {
    if (!BluetoothAudio_SupportsLinkCommands()) {
        SetStatus(LangString_BT_LINK_VERSION);
        return false;
    }
    std::unique_lock<std::mutex> lock(s_mutex);
    const auto revision = s_fact_revision;
    for (int attempt = 0; attempt < (forget ? 1 : 2); ++attempt) {
        lock.unlock();
        if (!Send(forget ? "AT+FACT=1\r\n" : "AT+DISCONNECT=1\r\n", forget ? "forget" : "disconnect")) {
            return false;
        }
        lock.lock();
        if (s_reply.wait_for(lock, std::chrono::seconds(2), [&] {
                return s_mode != BtMode::kMode2 ||
                       (forget ? s_fact_revision != revision : s_snapshot.connection == ConnState::kIdle);
            })) {
            return s_mode == BtMode::kMode2;
        }
    }
    ESP_LOGW(TAG, "operation=end_link forget=%d result=timeout", int(forget));
    SetStatusLocked(LangString_BT_COMMAND_FAILED);
    return false;
}

static void Connect(const BtDevice& device) {
    char command[32];
    std::snprintf(command, sizeof(command), "AT+CONNECT=%s\r\n", device.address);
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_mode != BtMode::kMode2) {
            return;
        }
        s_target = device;
        s_connect_deadline_us = esp_timer_get_time() + 30000000;
        s_snapshot.connection = ConnState::kConnecting;
        SetStatusLocked(LangString_BT_CONNECTING);
    }
    if (!Send(command, "connect")) {
        std::lock_guard<std::mutex> lock(s_mutex);
        ResetLinkLocked();
        ++s_snapshot.revision;
    }
}

void BluetoothConnectDevice(const BtDevice& device) {
    if (device.address[kAddrHexLen] || std::strspn(device.address, "0123456789ABCDEFabcdef") != kAddrHexLen) {
        SetStatus(LangString_BT_COMMAND_FAILED);
        return;
    }
    SubmitCommand([device] {
        bool disconnect;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_mode != BtMode::kMode2 || s_snapshot.connection == ConnState::kConnecting) {
                SetStatusLocked(LangString_BT_BUSY);
                return;
            }
            disconnect = s_snapshot.connection == ConnState::kConnected;
            if (disconnect && strcasecmp(s_target.address, device.address) == 0) {
                SetStatusLocked(LangString_QUICK_CONNECTED);
                return;
            }
        }
        if (!disconnect || EndLink(false)) {
            Connect(device);
        }
    }, TaskDomain::NetworkIo);
}

void BluetoothForgetDevice(const BtDevice& device) {
    const unsigned generation = SdAccessMountGeneration();
    SubmitCommand([device, generation] {
        std::unique_lock<std::mutex> lock(s_mutex);
        if (s_mode != BtMode::kMode2 || s_snapshot.connection == ConnState::kConnecting) {
            SetStatusLocked(LangString_BT_BUSY);
            return;
        }
        // FACT 无地址参数，仅允许清除当前连接的配对。
        if (s_snapshot.connection == ConnState::kConnected && strcasecmp(s_target.address, device.address) == 0) {
            lock.unlock();
            if (!EndLink(true)) {
                return;
            }
            lock.lock();
        }
        QueueDevicesLocked(BtDeviceAction::Remove, device, generation);
    }, TaskDomain::NetworkIo);
}

static void ApplyVoicePath(uint32_t bit, bool need_mic) {
    static std::mutex voice_mutex;
    std::lock_guard<std::mutex> serial(voice_mutex);
    std::unique_lock<std::mutex> lock(s_mutex);
    if (s_activity == BtActivity::Standby || s_mode != BtMode::kMode2 || s_snapshot.connection != ConnState::kConnected) {
        return;
    }
    if (need_mic) {
        s_voice_clients |= bit;
    } else {
        s_voice_clients &= ~bit;
    }
    const bool requested = s_voice_clients != 0;
    SetAudioPowerLocked(requested);
    if (requested == s_sco_up || (!need_mic && requested)) {
        return;
    }
    lock.unlock();
    if (need_mic && Send("AT+PP=1\r\n", "audio_prepare")) {
        vTaskDelay(pdMS_TO_TICKS(200));
        lock.lock();
        if (!s_voice_clients) {
            return;
        }
        lock.unlock();
        if (Send("AT+BTSCO=1\r\n", "sco_start")) {
            lock.lock();
            if (s_reply.wait_for(lock, std::chrono::milliseconds(800), [] {
                    return s_sco_up || !s_voice_clients;
                })) {
                return;
            }
            ESP_LOGW(TAG, "operation=sco_start result=timeout");
            lock.unlock();
        }
    }
    lock.lock();
    s_voice_clients = 0;
    SetAudioPowerLocked(s_mode == BtMode::kMode3);
    if (s_mode != BtMode::kMode2 || s_snapshot.connection != ConnState::kConnected) {
        return;
    }
    lock.unlock();
    if (Send("AT+BTSCO=0\r\n", "sco_stop")) {
        vTaskDelay(pdMS_TO_TICKS(200));
        lock.lock();
        if (s_sco_up && !s_reply.wait_for(lock, std::chrono::milliseconds(800), [] { return !s_sco_up; })) {
            ESP_LOGW(TAG, "operation=sco_stop result=timeout");
        }
        if (s_mode == BtMode::kMode2 && s_snapshot.connection == ConnState::kConnected) {
            lock.unlock();
            Send("AT+PP=1\r\n", "audio_resume");
        }
    }
}

void BluetoothRequestVoicePath(AudioClient client, bool need_mic) {
    ApplyVoicePath(static_cast<uint32_t>(client), need_mic);
}

bool BluetoothResetModule(std::function<bool()> ready) try {
    return SubmitCommand([ready = std::move(ready)] {
        PowerNeedHold reset(PowerNeed::PeripheralReset);
        if (!ready || !ready()) {
            SetStatus(LangString_BT_PWR_RESET_FAILED);
            return;
        }
        BtMode mode;
        BtDevice device;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (UpgradeInProgressLocked()) {
                SetStatusLocked(LangString_BT_BUSY);
                return;
            }
            device = s_target;
            mode = s_mode.exchange(BtMode::kNone);
            if (mode == BtMode::kNone) {
                mode = BtMode::kMode1;
            }
            s_rx_buffer.clear();
            SetUpgradeLocked(false);
            s_snapshot.scanning = false;
            ResetLinkLocked();
        }
        const auto error = power_hw_bt_power_reset();
        if (error != ESP_OK || !SimpleUart::getInstance().isInitialized()) {
            ESP_LOGE(TAG, "operation=reset result=failed error=%d", int(error));
            SetStatus(LangString_BT_PWR_RESET_FAILED);
            return;
        }
        SetStatus(LangString_BT_PWR_RESET_RECONNECT);
        const bool mode_ready = BluetoothAudio_WaitModeReady(kBluetoothAudioInitWaitMs);
        {
            // 串口先通知音频驱动，再由控制层更新连接状态。
            std::unique_lock<std::mutex> lock(s_mutex);
            if (!mode_ready || !s_reply.wait_for(lock, std::chrono::milliseconds(500), [mode] { return s_mode == mode; })) {
                ESP_LOGE(TAG, "operation=reset stage=mode_restore mode=%u", unsigned(mode));
                SetStatusLocked(LangString_BT_PWR_RESET_FAILED);
                return;
            }
        }
        if (mode == BtMode::kMode2 && device.address[0]) {
            vTaskDelay(pdMS_TO_TICKS(500));
            Connect(device);
        } else {
            SetStatus(LangString_BT_PWR_RESET_OK);
        }
    });
} catch (const std::bad_alloc&) {
    SetStatus(LangString_COMMON_MEMORY_RETRY);
    ESP_LOGE(TAG, "operation=reset stage=submit result=no_memory");
    return false;
}
