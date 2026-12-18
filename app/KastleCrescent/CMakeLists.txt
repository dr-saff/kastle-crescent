# SPDX-License-Identifier: MIT
create_kastle2_app(
    APP_NAME "kastle-crescent"
    APP_USB_NAME "Kastle Crescent"
    APP_USB_PREFIX "K2KC_"
    APP_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/AppKastleCrescent.cpp
)
# The audio path calls float, divide and memset/memcpy helpers (Tryads divides per sample): keep the Pico SDK
# wrappers in RAM so they can't stall on flash-cache misses while the UI thread runs code from flash
target_compile_definitions(kastle-crescent PRIVATE PICO_FLOAT_IN_RAM=1 PICO_DIVIDER_IN_RAM=1 PICO_MEM_IN_RAM=1)
