# Drives all relay GPIOs low in the 2nd-stage bootloader, long before app_main().
idf_component_register(SRCS "hooks.c" REQUIRES hal esp_rom)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bootloader_hooks_include")
