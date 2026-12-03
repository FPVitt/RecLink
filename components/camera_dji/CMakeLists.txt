idf_component_register(
    SRCS "dji_driver.c" "dji_duml.c" "dji_crc.c" "dji_enums.c" "nano_driver.c" "nano_proto.c"
    INCLUDE_DIRS "include"
    REQUIRES camera common cfg bt esp_hw_support
)
