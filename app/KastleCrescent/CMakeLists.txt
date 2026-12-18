# SPDX-License-Identifier: MIT
create_kastle2_app(
    APP_NAME "kastle-crescent"
    APP_USB_NAME "Kastle Crescent"
    APP_USB_PREFIX "K2KC_"
    APP_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/AppKastleCrescent.cpp
)
# The audio path calls float helpers (grain spawns, delay walks, control updates): keep the Pico SDK float
# wrappers in RAM so they can't stall on flash-cache misses while the UI thread runs float-heavy code from flash
target_compile_definitions(kastle-crescent PRIVATE PICO_FLOAT_IN_RAM=1)
