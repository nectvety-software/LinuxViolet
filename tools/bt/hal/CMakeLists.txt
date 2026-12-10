cmake_minimum_required(VERSION 3.16)
project(qeaf_bt_hal C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra -O2)

add_library(qeaf_bt_hal STATIC qeaf_bt_hal.c)
target_include_directories(qeaf_bt_hal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_executable(bt_diag bt_diag.c)
target_link_libraries(bt_diag qeaf_bt_hal)

install(TARGETS qeaf_bt_hal bt_diag
        RUNTIME DESTINATION bin
        ARCHIVE DESTINATION lib)
install(FILES udev/99-qca-wcn3990-bt.rules DESTINATION /lib/udev/rules.d)
install(PROGRAMS scripts/qca-bt-setup.sh DESTINATION /usr/lib/udev)
