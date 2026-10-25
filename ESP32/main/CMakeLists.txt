idf_component_register(
    SRCS "main.c" "ws_client.c" "config_store.c" "prov.c" "uart_bridge.c" "mqtt_uplink.c"
    # ../../shared/telemetry：与 STM32 和后端共用的统一帧格式定义
    INCLUDE_DIRS "." "../../shared/telemetry"
    # 配网页面直接嵌进固件，不需要文件系统（配网时也没有外网可拉资源）
    EMBED_FILES "prov_page.html"
)
