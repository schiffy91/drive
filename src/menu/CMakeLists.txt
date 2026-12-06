cmake_minimum_required(VERSION 3.20)
project(drive-dolphin-menu LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_AUTOMOC ON)
set(QT_MAJOR_VERSION 6)

find_package(ECM REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs)
include(KDECMakeSettings)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

find_package(Qt6 REQUIRED COMPONENTS Core Widgets)
find_package(KF6 REQUIRED COMPONENTS CoreAddons KIO)

kcoreaddons_add_plugin(drive-pin INSTALL_NAMESPACE "kf6/kfileitemaction" SOURCES DrivePinAction.cpp)
target_compile_definitions(drive-pin PRIVATE DRIVE_PROGRAM="${DRIVE_PROGRAM}")
target_link_libraries(drive-pin PRIVATE KF6::CoreAddons KF6::KIOWidgets)
