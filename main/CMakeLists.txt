idf_component_register(
    SRCS
        "main.cpp"
        "font8.cpp"
        "font12.cpp"
        "font16.cpp"
        "font20.cpp"
        "font24.cpp"
        "font48.cpp"
        "app_state_machine.c"
        "buzzer.c"
        "display_framebuffer.c"
        "epaper_manager.c"
        "http_manager.c"
        "nfc_reader.c"
        "provisioning_webserver.c"
        "softap_config.c"
        "time_manager.c"
        "dns_redirect.c"
        "wifi_manager.c"
        "nvs_config.c"
    INCLUDE_DIRS
        "."
    EMBED_TXTFILES
        "dev-ca.pem"
)

# Alles, was echte Build-Schritte erzeugt, nur im normalen Build-Durchlauf:
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
  find_program(GZIP_EXECUTABLE gzip REQUIRED)

  set(PORTAL_HTML    "${COMPONENT_DIR}/web/portal.html")
  set(PORTAL_HTML_GZ "${CMAKE_CURRENT_BINARY_DIR}/portal.html.gz")

  add_custom_command(
        OUTPUT  "${PORTAL_HTML_GZ}"
        COMMAND ${CMAKE_COMMAND} -E copy "${PORTAL_HTML}" "${CMAKE_CURRENT_BINARY_DIR}/portal.html"
        COMMAND ${GZIP_EXECUTABLE} -9 -n -f "${CMAKE_CURRENT_BINARY_DIR}/portal.html"
        DEPENDS "${PORTAL_HTML}"
        COMMENT "Erzeuge portal.html.gz"
    )
  add_custom_target(portal_gz DEPENDS "${PORTAL_HTML_GZ}")

  add_dependencies(${COMPONENT_LIB} portal_gz)
  target_add_binary_data(${COMPONENT_LIB} "${PORTAL_HTML_GZ}" BINARY)
endif()
