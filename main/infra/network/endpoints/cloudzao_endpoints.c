#include "sdkconfig.h"
#include "cloudzao_endpoints.h"

// Production endpoints.
// 本文件的地址从官方 Metalio E-Ink4-Plus v2.0.93 / v2.0.94 / v2.0.96 固件镜像中提取（明文 .rodata 字符串）。
// host 与 path 由 ApiUrl() 直接拼接，因此 host 不带结尾斜杠、path 必须以 '/' 开头。
#define CLOUDZAO_APP_STORE_URL "https://claw.cloudzao.cn/xiaozhi/api/v1/device/app-store"
#define CLOUDZAO_READING_SYNC_URL "https://claw.cloudzao.cn/xiaozhi/api/ink-screen/device/reading/sync"
#define CLOUDZAO_PROFILE_URL "https://claw.cloudzao.cn/xiaozhi/api/ink-screen/device/user-profile"
#define CLOUDZAO_PROFILE_CONFIRM_URL "https://claw.cloudzao.cn/xiaozhi/api/ink-screen/device/user-profile/ack"
#define CLOUDZAO_PROFILE_REBUILD_URL "https://claw.cloudzao.cn/xiaozhi/api/ink-screen/device/user-profile?full=1"
#define CLOUDZAO_APP_DOWNLOAD_URL "https://yun.cloudzao.com/download"
#define CLOUDZAO_PUSH_RESOURCES_HOST "https://claw.cloudzao.cn"
#define CLOUDZAO_RESOURCE_HOST "cloudzaoai.oss-rg-china-mainland.aliyuncs.com"
#define YUNXIN_OTA_URL "http://nrtc.netease.im/v1/ota?appkey=8924178bbb6267ef3802729cc9daaece"
#define YUNXIN_APP_KEY "8924178bbb6267ef3802729cc9daaece"

// v2.0.96 新增：应用安装结果上报路径（相对商店基址），取自官方 2.0.96 镜像。
const char cloudzao_path_app_store_install_report[] = "apps/install-result";
const char cloudzao_app_store_bug_reports_url[] =
    "https://admin.metalio.world/xiaozhi/api/v1/device/app-store/apps/%s/bug-reports";
const char cloudzao_host[] = "https://claw.cloudzao.cn";
const char yunxin_binding_url[] = "";
#if CONFIG_PRODUCT_GLOBAL
const char cloudzao_ota_url[] = "http://api.cloudzao.cn/xiaozhi/ota/";
// v2.0.96 新增：蓝牙芯片固件查询地址，取自官方 2.0.96 镜像。
const char cloudzao_bt_ota_url[] = "https://claw.cloudzao.cn/xiaozhi/api/ink-screen/bluetooth-firmwares/";
const char cloudzao_app_store_url[] = CLOUDZAO_APP_STORE_URL;
const char cloudzao_reading_sync_url[] = CLOUDZAO_READING_SYNC_URL;
// 以下 5 项为 v2.0.94 新增（设备资料/头像、App 下载二维码、公共资源域名），取自官方 2.0.94 镜像。
const char cloudzao_profile_url[] = CLOUDZAO_PROFILE_URL;
const char cloudzao_profile_confirm_url[] = CLOUDZAO_PROFILE_CONFIRM_URL;
const char cloudzao_profile_rebuild_url[] = CLOUDZAO_PROFILE_REBUILD_URL;
const char cloudzao_app_download_url[] = CLOUDZAO_APP_DOWNLOAD_URL;
const char yunxin_ota_url[] = YUNXIN_OTA_URL;
const char yunxin_app_key[] = YUNXIN_APP_KEY;
const char cloudzao_push_resources_host[] = CLOUDZAO_PUSH_RESOURCES_HOST;
const char cloudzao_resource_host[] = CLOUDZAO_RESOURCE_HOST;
#else
const char cloudzao_ota_url[] = "http://api.cloudzao.cn/xiaozhi/ota/";
// v2.0.96 新增：蓝牙芯片固件查询地址，取自官方 2.0.96 镜像。
const char cloudzao_bt_ota_url[] = "https://claw.cloudzao.cn/xiaozhi/api/ink-screen/bluetooth-firmwares/";
const char cloudzao_app_store_url[] = CLOUDZAO_APP_STORE_URL;
const char cloudzao_reading_sync_url[] = CLOUDZAO_READING_SYNC_URL;
// 以下 5 项为 v2.0.94 新增（设备资料/头像、App 下载二维码、公共资源域名），取自官方 2.0.94 镜像。
const char cloudzao_profile_url[] = CLOUDZAO_PROFILE_URL;
const char cloudzao_profile_confirm_url[] = CLOUDZAO_PROFILE_CONFIRM_URL;
const char cloudzao_profile_rebuild_url[] = CLOUDZAO_PROFILE_REBUILD_URL;
const char cloudzao_app_download_url[] = CLOUDZAO_APP_DOWNLOAD_URL;
const char yunxin_ota_url[] = YUNXIN_OTA_URL;
const char yunxin_app_key[] = YUNXIN_APP_KEY;
const char cloudzao_push_resources_host[] = CLOUDZAO_PUSH_RESOURCES_HOST;
const char cloudzao_resource_host[] = CLOUDZAO_RESOURCE_HOST;
#endif
const char yunxin_websocket_url[] = "wss://mps.yunxinvcloud.com/";
const char yunxin_token[] = "";
const char cloudzao_dictionaries_url[] = "https://admin.metalio.world/xiaozhi/api/ink-screen/device/dictionaries/";
const char cloudzao_book_tools_url[] = "";
const char cloudzao_font_pack_download_url[] =
    "https://cloudzaoai.oss-rg-china-mainland.aliyuncs.com/fonts/extended-fonts.fontpack";
const char cloudzao_path_asr_transcribe[] = "";
const char cloudzao_path_checklist_items_all[] = "/xiaozhi/api/checklist/items/all";
const char cloudzao_path_checklist_item_prefix[] = "/xiaozhi/api/checklist/items/";
const char cloudzao_path_checklist_item_complete_suffix[] = "/complete";
const char cloudzao_path_weather_latest[] = "/xiaozhi/api/weather/latest";
const char cloudzao_path_device_settings_tts[] = "/xiaozhi/api/device/settings/tts";
const char cloudzao_audiobook_preview_url[] = "https://api.cloudzao.cn/xiaozhi/device/audiobook/preview";
const char cloudzao_audiobook_voices_url[] = "https://api.cloudzao.cn/xiaozhi/device/audiobook/voices";
const char cloudzao_audiobook_ws_url[] = "wss://claw.cloudzao.cn/xiaozhi/device/audiobook/ws";
const char cloudzao_path_push_resources_next[] = "/xiaozhi/api/ink-screen/device/push-resources/next";
const char cloudzao_path_push_resources[] = "/xiaozhi/api/ink-screen/device/push-resources";
const char cloudzao_plan_balance_url[] = "https://claw.cloudzao.cn/xiaozhi/api/ink-screen/device/plan/balance";
const char cloudzao_vision_upload_host[] = "https://claw.cloudzao.cn";
const char cloudzao_path_vision_upload[] = "/xiaozhi/mcp/vision/upload";

const char cloudzao_log_upload_host[] = "https://claw.cloudzao.cn";
const char cloudzao_path_device_logs[] = "/xiaozhi/api/ink-screen/device/logs";

const char cloudzao_workbuddy_host[] = "https://admin.metalio.world/xiaozhi";
const char cloudzao_path_workbuddy_authorization[] = "/api/workbuddy/device/authorization";
const char cloudzao_path_workbuddy_authorization_sessions[] = "/api/workbuddy/device/authorization-sessions";
const char cloudzao_path_workbuddy_text_turn[] = "/api/workbuddy/device/turn/text";
const char cloudzao_path_workbuddy_asr_stream[] = "/api/workbuddy/device/asr/stream?format=opus";
const char cloudzao_path_workbuddy_local_messages[] = "/api/workbuddy/device/localassistant/message";
const char cloudzao_path_workbuddy_local_status[] = "/api/workbuddy/device/localassistant";
const char cloudzao_path_workbuddy_local_reply[] = "/api/workbuddy/device/localassistant/reply";
