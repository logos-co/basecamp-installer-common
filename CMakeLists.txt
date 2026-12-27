cmake_minimum_required(VERSION 3.20)
project(BasecampInstallerCommon VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(BASECAMP_INSTALLER_BUILD_QT "Build basecamp_installer_qt Host-Shell Qt6/QML target" ON)
option(BASECAMP_INSTALLER_BUILD_TESTS "Build unit tests" ON)
set(BASECAMP_ICU_STATIC_DIR "" CACHE PATH "Optional prefix containing static-PIC libicu{i18n,uc,data}.a")
set(BASECAMP_INSTALLER_CLIENTS_DIR "" CACHE PATH
    "Generated logos_package_manager, lcn.storage_fetch and intents_module client headers (flake clientHeaders)")
if(NOT BASECAMP_INSTALLER_CLIENTS_DIR)
    message(FATAL_ERROR "BASECAMP_INSTALLER_CLIENTS_DIR must name the generated client headers")
endif()

find_package(LogosSdk REQUIRED)
find_package(LogosViewModule REQUIRED)

if(BASECAMP_ICU_STATIC_DIR)
    set(_icu_inc "${BASECAMP_ICU_STATIC_DIR}/include")
    set(_icu_i18n "${BASECAMP_ICU_STATIC_DIR}/lib/libicui18n.a")
    set(_icu_uc "${BASECAMP_ICU_STATIC_DIR}/lib/libicuuc.a")
    set(_icu_data "${BASECAMP_ICU_STATIC_DIR}/lib/libicudata.a")
    foreach(_f "${_icu_i18n}" "${_icu_uc}" "${_icu_data}")
        if(NOT EXISTS "${_f}")
            message(FATAL_ERROR "BASECAMP_ICU_STATIC_DIR missing required static archive: ${_f}")
        endif()
    endforeach()
    set(_icu_link_libs "${_icu_i18n}" "${_icu_uc}" "${_icu_data}")
    set(_icu_include_dirs "${_icu_inc}")
    set(BASECAMP_ICU_IS_STATIC TRUE)
else()
    find_package(ICU REQUIRED COMPONENTS uc i18n)
    set(_icu_link_libs ICU::i18n ICU::uc)
    set(_icu_include_dirs "")
    set(BASECAMP_ICU_IS_STATIC FALSE)
endif()

# ── 1. basecamp_installer_core (100% Qt-free C++20) ─────────────────────────
add_library(basecamp_installer_core STATIC
    third_party/blake3/blake3.c
    third_party/blake3/blake3_dispatch.c
    third_party/blake3/blake3_portable.c
    src/core/Approval.cpp
    src/core/Availability.cpp
    src/core/Blake3.cpp
    src/core/InstallProgress.cpp
    src/core/Installer.cpp
    src/core/PackageFilter.cpp
    src/core/PackageRows.cpp
    src/core/PackageTrust.cpp
    src/core/RepositoryLabels.cpp
    src/core/RouteClients.cpp
    src/core/RowState.cpp
    src/core/Semver.cpp
    src/core/Trust.cpp
    src/core/Types.cpp
)
add_library(BasecampInstaller::core ALIAS basecamp_installer_core)

set_target_properties(basecamp_installer_core PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_compile_definitions(basecamp_installer_core PRIVATE
    BLAKE3_NO_SSE2=1
    BLAKE3_NO_SSE41=1
    BLAKE3_NO_AVX2=1
    BLAKE3_NO_AVX512=1
    BLAKE3_USE_NEON=0
    BLAKE3_API=
    BLAKE3_PRIVATE=
)

target_include_directories(basecamp_installer_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/blake3
        ${BASECAMP_INSTALLER_CLIENTS_DIR}
)
if(_icu_include_dirs)
    target_include_directories(basecamp_installer_core SYSTEM PUBLIC ${_icu_include_dirs})
endif()

target_link_libraries(basecamp_installer_core
    PUBLIC
        LogosSdk::sdk
        LogosViewModule::view_cbor
        ${_icu_link_libs}
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(basecamp_installer_core PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wpedantic -Werror>
    )
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(basecamp_installer_core PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-fno-gnu-unique>
        )
    endif()
endif()

# ── 2. basecamp_installer_qt (Host-Shell Qt6/QML layer) ─────────────────────
if(BASECAMP_INSTALLER_BUILD_QT)
    find_package(Qt6 REQUIRED COMPONENTS Core Qml)

    add_library(basecamp_installer_qt STATIC
        include/logos/installer/qt/IntentConsentPresenter.h
        include/logos/installer/qt/PagingProxy.h
        src/qt/IntentConsentPresenter.cpp
        src/qt/PagingProxy.cpp
    )
    add_library(BasecampInstaller::qt ALIAS basecamp_installer_qt)
    set_target_properties(basecamp_installer_qt PROPERTIES AUTOMOC ON)
    target_include_directories(basecamp_installer_qt
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )
    target_link_libraries(basecamp_installer_qt
        PUBLIC
            basecamp_installer_core
            Qt6::Core
            Qt6::Qml
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(basecamp_installer_qt PRIVATE -Wall -Wextra -Werror)
    endif()
endif()

# ── 3. Installation & CMake package export ──────────────────────────────────
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS basecamp_installer_core
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
if(BASECAMP_INSTALLER_BUILD_QT)
    install(TARGETS basecamp_installer_qt
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )
endif()

install(DIRECTORY include/logos DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY qml/Installer DESTINATION ${CMAKE_INSTALL_DATADIR}/basecamp-installer-common/qml)
install(FILES cmake/BasecampInstallerCommon.cmake
    DESTINATION ${CMAKE_INSTALL_DATADIR}/basecamp-installer-common/cmake)
install(FILES LICENSE-APACHE-v2 LICENSE-MIT
    DESTINATION ${CMAKE_INSTALL_DATADIR}/basecamp-installer-common)

configure_file(
    cmake/BasecampInstallerCommonConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/BasecampInstallerCommonConfig.cmake"
    @ONLY
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/BasecampInstallerCommonConfig.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/BasecampInstallerCommon
)

# ── 4. Unit tests ───────────────────────────────────────────────────────────
if(BASECAMP_INSTALLER_BUILD_TESTS)
    enable_testing()

    add_executable(tst_installer_core tests/cpp/tst_installer_core.cpp)
    set_target_properties(tst_installer_core PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
    target_link_libraries(tst_installer_core PRIVATE basecamp_installer_core)
    target_include_directories(tst_installer_core PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/core
        ${BASECAMP_INSTALLER_CLIENTS_DIR}
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(tst_installer_core PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME installer_core COMMAND tst_installer_core)

    if(BASECAMP_ICU_IS_STATIC)
        # The library with ICU's stand-in for its data in the place of the tables.
        add_executable(tst_no_tables tests/cpp/tst_no_tables.cpp)
        add_dependencies(tst_no_tables basecamp_installer_core)
        target_include_directories(tst_no_tables PRIVATE include)
        target_include_directories(tst_no_tables SYSTEM PRIVATE ${_icu_include_dirs})
        target_link_libraries(tst_no_tables PRIVATE
            $<TARGET_FILE:basecamp_installer_core> LogosSdk::sdk LogosViewModule::view_cbor
            "${_icu_i18n}" "${_icu_uc}" "${BASECAMP_ICU_STATIC_DIR}/stand-in/libicudata.a")
        add_test(NAME tst_no_tables COMMAND tst_no_tables)
    endif()

    # The route clients on the SDK's lease, against a Runtime Control whose routes end.
    add_executable(tst_route_lease tests/cpp/tst_route_lease.cpp)
    set_target_properties(tst_route_lease PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
    target_link_libraries(tst_route_lease PRIVATE basecamp_installer_core)
    target_include_directories(tst_route_lease PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/cpp
        ${BASECAMP_INSTALLER_CLIENTS_DIR}
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(tst_route_lease PRIVATE -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
    endif()
    add_test(NAME route_lease COMMAND tst_route_lease)

    if(BASECAMP_INSTALLER_BUILD_QT)
        add_executable(tst_installer_qt tests/cpp/tst_installer_qt.cpp)
        target_link_libraries(tst_installer_qt PRIVATE basecamp_installer_qt)
        if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_options(tst_installer_qt PRIVATE -Wall -Wextra -Werror)
        endif()
        add_test(NAME installer_qt COMMAND tst_installer_qt)
    endif()
endif()
