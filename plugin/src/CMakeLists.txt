cmake_minimum_required(VERSION 3.16)

project(dynamic-wallpaper-plugin)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick Concurrent)
qt_standard_project_setup()
include(KDEInstallDirs)
# Note: no libplasma link needed — the engine is a plain QObject, and the
# WallpaperItem QML base type is provided by libplasma's runtime QML plugin.
# Re-add `find_package(Plasma)` + `Plasma::Plasma` if Plasma::* C++ types are
# ever used directly (then also install kf6-kconfig-devel).

# macOS HEIC decode + the `apple_desktop:h24` schedule (binary plist)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBHEIF REQUIRED IMPORTED_TARGET libheif)
pkg_check_modules(LIBPLIST REQUIRED IMPORTED_TARGET libplist-2.0)

# TODO: solar mode -> QtPositioning
# find_package(Qt6 REQUIRED COMPONENTS Positioning)

# Types are registered through QML_ELEMENT / QML_VALUE_TYPE; qt_add_qml_module
# generates the qmldir, qmltypes and the plugin target.
qt_add_qml_module(dynamicplugin
    URI org.osmoze.plasma.wallpapers.dynamic
    VERSION 1.0
    SOURCES
        dynamicwallpaper.cpp
        dynamicwallpaper.h
)

target_link_libraries(dynamicplugin
    PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::Concurrent
        PkgConfig::LIBHEIF
        PkgConfig::LIBPLIST
)

set(QML_MODULE_DIR ${KDE_INSTALL_QMLDIR}/org/osmoze/plasma/wallpapers/dynamic)

install(TARGETS dynamicplugin dynamicpluginplugin
    DESTINATION ${QML_MODULE_DIR}
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/qmldir
    ${CMAKE_CURRENT_BINARY_DIR}/dynamicplugin.qmltypes
    DESTINATION ${QML_MODULE_DIR}
    BUILD_DEPENDS dynamicplugin_qmltyperegistration
)
