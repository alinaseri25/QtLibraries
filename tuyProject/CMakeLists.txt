cmake_minimum_required(VERSION 3.16)
project(TuyaQtDevices VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Gui Network)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Gui Network)
if(QT_VERSION_MAJOR EQUAL 5 AND Qt5Core_VERSION VERSION_LESS 5.15)
    message(FATAL_ERROR "Qt 5.15 or newer is required")
endif()
find_package(OpenSSL REQUIRED COMPONENTS Crypto)

add_library(tuya_qt_devices
    TuyaDevicesClient.cpp
    TuyaDevicesClient.h
    TuyaLocalClient.cpp
    TuyaLocalClient.h
    TuyaQrCode.cpp
    TuyaQrCode.h
)
add_library(TuyaQtDevices::tuya_qt_devices ALIAS tuya_qt_devices)
target_include_directories(tuya_qt_devices PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(tuya_qt_devices PUBLIC
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Network
    OpenSSL::Crypto
)
target_compile_definitions(tuya_qt_devices PRIVATE QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII)

include(GNUInstallDirs)
install(TARGETS tuya_qt_devices EXPORT TuyaQtDevicesTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES TuyaDevicesClient.h TuyaLocalClient.h TuyaQrCode.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT TuyaQtDevicesTargets
    NAMESPACE TuyaQtDevices::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/TuyaQtDevices
)
