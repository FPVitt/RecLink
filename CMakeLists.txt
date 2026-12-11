# FC <-> Action-Cam Bridge  --  top-level project file
# Build:  idf.py set-target esp32c3   (production)  |  esp32s3 (dev)
#         idf.py build
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Firmware version string surfaced in /api/status.fw and the OTA image header.
set(PROJECT_VER "0.5.0")

project(fc_cam_bridge)

# Also write the app image under a descriptive name: RecLink-<board>-<version>.bin
# (board = the RecLink PCB, supermini, s3zero, f7v3, ...; set by CONFIG_BRIDGE_IMAGE_NAME).
if(CONFIG_BRIDGE_IMAGE_NAME)
    set(_img_board "${CONFIG_BRIDGE_IMAGE_NAME}")
else()
    set(_img_board "${IDF_TARGET}")
endif()
add_custom_command(TARGET app POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy "${build_dir}/${PROJECT_BIN}"
            "${build_dir}/RecLink-${_img_board}-${PROJECT_VER}.bin"
    COMMENT "Image: RecLink-${_img_board}-${PROJECT_VER}.bin")
