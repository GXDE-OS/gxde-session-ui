find_package(PkgConfig REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Widgets)
find_package(GxdeBerneseQt6 0.1 CONFIG REQUIRED)
find_package(X11 REQUIRED)

pkg_check_modules(NETWORK_SECRET REQUIRED IMPORTED_TARGET dtk2widget)

add_executable(dnetwork-secret-dialog
    main.cpp
    networksecretdialog.cpp
    resources.qrc
    ${CMAKE_SOURCE_DIR}/global_util/sessiontype.cpp
)

target_link_libraries(dnetwork-secret-dialog PRIVATE
    Qt6::Widgets
    PkgConfig::NETWORK_SECRET
    GxdeBernese::Qt6
    ${X11_LIBRARIES}
)
target_include_directories(dnetwork-secret-dialog PRIVATE
    ${CMAKE_SOURCE_DIR}/global_util
    ${X11_INCLUDE_DIR}
)
target_compile_features(dnetwork-secret-dialog PRIVATE cxx_std_17)

install(TARGETS dnetwork-secret-dialog DESTINATION /usr/lib/deepin-daemon/)
