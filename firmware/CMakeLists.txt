cmake_minimum_required(VERSION 3.16)

# Die HAL liegt in components/hal/fw_hal: ein Komponentenname "hal" wuerde die
# gleichnamige IDF-Komponente verdraengen.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components/hal")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# hal.h ist fuer alle Komponenten sichtbar
idf_build_set_property(INCLUDE_DIRECTORIES "${CMAKE_CURRENT_LIST_DIR}/components/hal/include" APPEND)
project(ac69_local)

# Eigene Komponenten: HAL als Abhaengigkeit nachtragen und vollstaendig linken,
# damit ihre Funktionen die schwachen Ersatzfunktionen in main sicher ersetzen.
idf_component_get_property(hal_lib fw_hal COMPONENT_LIB)
foreach(c ui ports cloudbuster net web)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/components/${c}/CMakeLists.txt")
        idf_component_get_property(lib ${c} COMPONENT_LIB)
        target_link_libraries(${lib} PRIVATE ${hal_lib})
        target_link_libraries(${CMAKE_PROJECT_NAME}.elf PRIVATE
            "-Wl,--whole-archive" ${lib} "-Wl,--no-whole-archive")
    endif()
endforeach()
