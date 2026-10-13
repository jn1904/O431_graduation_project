idf_component_register(
    SRCS "main.c" "ws_client.c" "config_store.c" "prov.c"
    INCLUDE_DIRS "."
    # 配网页面直接嵌进固件，不需要文件系统（配网时也没有外网可拉资源）
    EMBED_FILES "prov_page.html"
)
