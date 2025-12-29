#----------------------------------
# SMS webhook and client
add_library(sms_webhook SHARED
        src/web_hook_preload.c
)
target_compile_definitions(sms_webhook PRIVATE
        SOCK_NAME="/var/sms_webhook"
)
apply_common_settings(sms_webhook)
install(TARGETS sms_webhook DESTINATION lib)

#----------------------------------
add_executable(sms_webhook_client
        src/web_hook_client.c
)
target_compile_definitions(sms_webhook_client PRIVATE
        SOCK_NAME="/var/sms_webhook"
)
apply_common_settings(sms_webhook_client)
install(TARGETS sms_webhook_client DESTINATION bin)

#----------------------------------
# Device webhook and client
add_library(device_webhook SHARED
        src/web_hook_preload.c
)
target_compile_definitions(device_webhook PRIVATE
        SOCK_NAME="/var/device_webhook"
)
apply_common_settings(device_webhook)
install(TARGETS device_webhook DESTINATION lib)

#----------------------------------
add_executable(device_webhook_client
        src/web_hook_client.c
)
target_compile_definitions(device_webhook_client PRIVATE
        SOCK_NAME="/var/device_webhook"
)
apply_common_settings(device_webhook_client)
install(TARGETS device_webhook_client DESTINATION bin)
