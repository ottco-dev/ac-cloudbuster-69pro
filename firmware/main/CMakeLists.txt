# Komponenten ohne CMakeLists.txt (noch nicht geschrieben) werden durch stubs.c ersetzt.
set(deps fw_hal esp_timer nvs_flash esp_wifi esp_driver_uart esp_driver_usb_serial_jtag console log)
set(incs ".")
set(missing "")
foreach(c ui ports cloudbuster net web)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../components/${c}/CMakeLists.txt")
        list(APPEND deps ${c})
    else()
        list(APPEND incs "../components/${c}/include")
        list(APPEND missing ${c})
    endif()
endforeach()

idf_component_register(SRCS "main.c" "console.c" "stubs.c"
                       INCLUDE_DIRS ${incs}
                       PRIV_REQUIRES ${deps})

foreach(c ${missing})
    string(TOUPPER ${c} C)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE STUB_${C})
    message(WARNING "Komponente ${c} fehlt: Ersatzfunktionen aus main/stubs.c")
endforeach()
