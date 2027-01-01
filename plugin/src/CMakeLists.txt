cmake_minimum_required(VERSION 3.16)

project(dynamic-wallpaper-plugin)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick)
find_package(Plasma REQUIRED)   # KF6 libplasma -> Plasma::Plasma (Plasma 6 only)

# macOS HEIC decode + the `apple_desktop:h24` schedule (binary plist)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBHEIF REQUIRED IMPORTED_TARGET libheif)
pkg_check_modules(LIBPLIST REQUIRED IMPORTED_TARGET libplist-2.0)

# TODO: solar mode -> QtPositioning
# find_package(Qt6 REQUIRED COMPONENTS Positioning)

qt_add_qml_module(dynamicplugin
    URI org.osmoze.plasma.wallpapers.dynamic
    VERSION 1.0
    SOURCES
        dynamicwallpaper.cpp
        plugin.cpp
        dynamicwallpaper.h
    QML_FILES
        ../package/contents/ui/qmldir
)

target_link_libraries(dynamicplugin
    PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Plasma::Plasma
        PkgConfig::LIBHEIF
        PkgConfig::LIBPLIST
)

install(TARGETS dynamicplugin DESTINATION ${KDE_INSTALL_QMLDIR}/org/osmoze/plasma/wallpapers/dynamic)
