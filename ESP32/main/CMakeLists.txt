idf_component_register(
    SRCS "main.c" "ws_client.c" "config_store.c" "prov.c" "uart_bridge.c" "mqtt_uplink.c"
    # 统一帧格式定义目录（与 STM32 / 后端共用）
    INCLUDE_DIRS "." "../../shared/telemetry"
    # 配网页嵌入固件，不依赖文件系统
    EMBED_FILES "prov_page.html"
)
