# The optional last argument is the folder that the app is installed in, which becomes a submenu
function(custom_menu_add_app option order target)
    set(app_filename "${order}-${target}")

    if (option)
        if (NOT ${option})
            message(STATUS "Skipping build of app: ${target}")
            return()
        endif ()
    endif ()

    file(GLOB_RECURSE APP_CXX_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${target}/src/*.cpp"
    )
    file(GLOB_RECURSE APP_C_SOURCES CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${target}/src/*.c"
    )

    add_library(${target} SHARED ${APP_CXX_SOURCES} ${APP_C_SOURCES})

    target_include_directories(${target} PRIVATE
            "${COMMON_INCLUDE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/${target}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/../ui/vendor"
            "${CMAKE_CURRENT_SOURCE_DIR}/../ui/include"
            "${ASSETS_INCLUDE_DIR}"
            "${SYMBOLS_INCLUDE_DIR}"
    )

    target_link_libraries(${target} PRIVATE ui balong_custom_menu)

    set_target_properties(${target} PROPERTIES
            PREFIX ""
            OUTPUT_NAME "${app_filename}"
    )
    apply_common_settings(${target})

    add_dependencies(
            ${target}
            generate_asset_headers
            generate_font_headers
    )

    install(TARGETS ${target} DESTINATION "apps/${ARGN}")
endfunction()

set(APPS_SETTINGS_FOLDER 990-settings CACHE STRING "Folder of the management apps")
set(APPS_DEMOS_FOLDER 999-demos CACHE STRING "Folder of the demo apps")

option(APPS_SHELL_BINDING "Build Shell Binding App" ON)
set(APPS_SHELL_BINDING_ORDER 0 CACHE STRING "Order of Shell Binding App in Menu")

option(APPS_SMS "Build SMS App" ON)
set(APPS_SMS_ORDER 1 CACHE STRING "Order of SMS App in Menu")

option(APPS_SIM_TOOLKIT "Build SIM Toolkit App" ON)
set(APPS_SIM_TOOLKIT_ORDER 10 CACHE STRING "Order of SIM Toolkit App in Menu")

option(APPS_ESIM_MANAGER "Build eSIM Manager App" ON)
set(APPS_ESIM_MANAGER_ORDER 11 CACHE STRING "Order of eSIM Manager App in Menu")

option(APPS_WIFI "Build Wi-Fi App" ON)
set(APPS_WIFI_ORDER 20 CACHE STRING "Order of Wi-Fi App in Menu")

option(APPS_USB_GADGET "Build USB Gadget App" ON)
set(APPS_USB_GADGET_ORDER 30 CACHE STRING "Order of USB Gadget App in Menu")

option(APPS_LUA_BINDING "Build Lua Binding App" ON)
set(APPS_LUA_BINDING_ORDER 0 CACHE STRING "Order of Lua Binding App in Menu")

option(APPS_POWER "Build Power App" ON)
set(APPS_POWER_ORDER 990 CACHE STRING "Order of Power App in Menu")

option(APPS_MATRIX "Build Matrix App" ON)
set(APPS_MATRIX_ORDER 998 CACHE STRING "Order of Matrix App in Menu")

option(APPS_HELLO_WORLD "Build Hello World App" ON)
set(APPS_HELLO_WORLD_ORDER 999 CACHE STRING "Order of Hello World App in Menu")

custom_menu_add_app(APPS_SHELL_BINDING ${APPS_SHELL_BINDING_ORDER} shell_binding ${APPS_DEMOS_FOLDER})
custom_menu_add_app(APPS_SMS ${APPS_SMS_ORDER} sms)
custom_menu_add_app(APPS_SIM_TOOLKIT ${APPS_SIM_TOOLKIT_ORDER} sim_toolkit)
custom_menu_add_app(APPS_ESIM_MANAGER ${APPS_ESIM_MANAGER_ORDER} esim_manager ${APPS_SETTINGS_FOLDER})
custom_menu_add_app(APPS_WIFI ${APPS_WIFI_ORDER} wifi ${APPS_SETTINGS_FOLDER})
custom_menu_add_app(APPS_USB_GADGET ${APPS_USB_GADGET_ORDER} usb_gadget ${APPS_SETTINGS_FOLDER})
custom_menu_add_app(APPS_LUA_BINDING ${APPS_LUA_BINDING_ORDER} lua_binding ${APPS_DEMOS_FOLDER})
custom_menu_add_app(APPS_POWER ${APPS_POWER_ORDER} power ${APPS_SETTINGS_FOLDER})
custom_menu_add_app(APPS_MATRIX ${APPS_MATRIX_ORDER} matrix ${APPS_DEMOS_FOLDER})
custom_menu_add_app(APPS_HELLO_WORLD ${APPS_HELLO_WORLD_ORDER} hello_world ${APPS_DEMOS_FOLDER})

if (APPS_WIFI)
    # Not in the apps folder, where it would be a menu entry
    install(PROGRAMS wifi/wifi_control.sh DESTINATION bin)
endif ()

if (APPS_LUA_BINDING)
    include(FetchContent)
    FetchContent_Declare(lua
            URL https://www.lua.org/ftp/lua-5.4.8.tar.gz
            URL_HASH SHA256=4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae
    )
    FetchContent_MakeAvailable(lua) # only downloads it, since it doesn't use CMake

    file(GLOB LUA_SOURCES "${lua_SOURCE_DIR}/src/*.c")
    list(FILTER LUA_SOURCES EXCLUDE REGEX "/luac?\\.c$")
    # When built as C++, Lua uses exceptions for errors, so the binding's destructors are always called
    set_source_files_properties(${LUA_SOURCES} PROPERTIES LANGUAGE CXX)

    add_library(lua_static STATIC ${LUA_SOURCES})
    set_target_properties(lua_static PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)
    target_include_directories(lua_static PUBLIC "${lua_SOURCE_DIR}/src")
    target_compile_definitions(lua_static PRIVATE LUA_USE_POSIX l_seeknum=long)
    # Avoid functions that aren't available in old Android versions. CMake doesn't support macros with arguments as
    # definitions.
    target_compile_options(lua_static PRIVATE
            "-Dlua_getlocaledecpoint()='.'"
            "-Dl_fseek(f,o,w)=fseek(f,o,w)"
            "-Dl_ftell(f)=ftell(f)"
    )
    target_link_libraries(lua_binding PRIVATE lua_static)

    file(GLOB LUA_SCRIPTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/*.lua")
    install(FILES ${LUA_SCRIPTS} DESTINATION apps)
endif ()
