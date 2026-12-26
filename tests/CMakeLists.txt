# A standalone project that builds the whole tree with sanitizers, plus the tests. See README.md
cmake_minimum_required(VERSION 3.14)
project(balong_oled_tests C CXX)

set(CMAKE_CXX_STANDARD 23)
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif ()
set(ENABLE_SANITIZERS ON CACHE BOOL "" FORCE)
set(DEBUG_MESSAGES ON CACHE BOOL "" FORCE)
set(STRIP OFF CACHE BOOL "" FORCE)

get_filename_component(REPO "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(CUSTOM_MENU "${REPO}/custom-menu")
add_subdirectory("${REPO}" product)
set(GENERATED "${CMAKE_BINARY_DIR}/product/custom-menu")

# Preloaded into the emulator
add_library(test_shim SHARED shim.cpp fakes.cpp)
target_include_directories(test_shim PRIVATE . "${CUSTOM_MENU}/ui/vendor")

# Used by wifi_control.sh
add_executable(fake_luarun fake_luarun.cpp)
target_link_libraries(fake_luarun PRIVATE lua_static m)

add_executable(unit_tests
        fakes.cpp
        unit/unit.cpp
        unit/test_ui.cpp
        unit/test_at_client.cpp
        unit/test_subprocess.cpp
        unit/test_demo_apps.cpp
        unit/test_scripts.cpp
        unit/test_sim_toolkit.cpp
        unit/test_esim_manager.cpp
        unit/test_power.cpp
        unit/test_sms.cpp
        unit/test_wifi.cpp
        unit/test_usb_gadget.cpp
        "${CUSTOM_MENU}/apps/sim_toolkit/src/stk_client.cpp"
        "${CUSTOM_MENU}/apps/esim_manager/src/esim_client.cpp"
        "${CUSTOM_MENU}/apps/wifi/src/wifi_client.cpp"
        "${CUSTOM_MENU}/apps/usb_gadget/src/usb_client.cpp"
)
target_include_directories(unit_tests PRIVATE
        .
        "${REPO}/include"
        "${CUSTOM_MENU}/include"
        "${CUSTOM_MENU}/ui/include"
        "${CUSTOM_MENU}/ui/vendor"
        "${CUSTOM_MENU}/apps/sim_toolkit/include"
        "${CUSTOM_MENU}/apps/esim_manager/include"
        "${CUSTOM_MENU}/apps/wifi/include"
        "${CUSTOM_MENU}/apps/usb_gadget/include"
        "${GENERATED}/generated_assets"
        "${GENERATED}/generated_fonts"
        "${GENERATED}/generated_symbols"
)
target_compile_definitions(unit_tests PRIVATE APPS_DIR="${GENERATED}/apps" SCRIPTS_DIR="${CUSTOM_MENU}/scripts")
target_link_libraries(unit_tests PRIVATE ui ${CMAKE_DL_LIBS})
# The apps, that are loaded at runtime, use the functions defined by the executable
set_target_properties(unit_tests PROPERTIES ENABLE_EXPORTS ON)
apply_common_settings(unit_tests)
add_dependencies(unit_tests
        generate_asset_headers generate_font_headers
        hello_world matrix shell_binding lua_binding sim_toolkit esim_manager power sms wifi usb_gadget fake_luarun
)

enable_testing()
foreach (group ui at_client subprocess hello_world matrix shell lua sim_toolkit esim_manager power sms wifi usb_gadget e2e fuzz)
    add_test(NAME ${group}
            COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/run.py" --build "${CMAKE_BINARY_DIR}" ${group}/)
endforeach ()
