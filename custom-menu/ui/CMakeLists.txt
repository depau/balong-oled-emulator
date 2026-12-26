add_library(ui SHARED
        src/clay.c
        src/image.cpp
        src/at_client.cpp
        src/loading_screen.cpp
        src/subprocess.cpp
)
target_include_directories(ui PRIVATE
        "${COMMON_INCLUDE_DIR}"
        "${ASSETS_INCLUDE_DIR}"
        "${SYMBOLS_INCLUDE_DIR}"
        vendor
        include
)
add_dependencies(ui
        generate_asset_headers
        generate_font_headers
)
apply_common_settings(ui)

install(TARGETS ui DESTINATION lib)
