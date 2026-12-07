# Helper variables for consumers inspecting source trees directly.
get_filename_component(_bic_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

set(BASECAMP_INSTALLER_COMMON_INCLUDE_DIRS "${_bic_root}/include")
set(BASECAMP_INSTALLER_COMMON_QML_DIR "${_bic_root}/qml")

set(BASECAMP_INSTALLER_CORE_SOURCES
    "${_bic_root}/third_party/blake3/blake3.c"
    "${_bic_root}/third_party/blake3/blake3_dispatch.c"
    "${_bic_root}/third_party/blake3/blake3_portable.c"
    "${_bic_root}/src/core/Approval.cpp"
    "${_bic_root}/src/core/Availability.cpp"
    "${_bic_root}/src/core/Blake3.cpp"
    "${_bic_root}/src/core/InstallProgress.cpp"
    "${_bic_root}/src/core/Installer.cpp"
    "${_bic_root}/src/core/PackageFilter.cpp"
    "${_bic_root}/src/core/PackageRows.cpp"
    "${_bic_root}/src/core/PackageTrust.cpp"
    "${_bic_root}/src/core/RepositoryLabels.cpp"
    "${_bic_root}/src/core/RowState.cpp"
    "${_bic_root}/src/core/Semver.cpp"
    "${_bic_root}/src/core/Trust.cpp"
    "${_bic_root}/src/core/Types.cpp"
)

set(BASECAMP_INSTALLER_QT_SOURCES
    "${_bic_root}/include/logos/installer/qt/IntentConsentPresenter.h"
    "${_bic_root}/include/logos/installer/qt/PagingProxy.h"
    "${_bic_root}/src/qt/IntentConsentPresenter.cpp"
    "${_bic_root}/src/qt/PagingProxy.cpp"
)

unset(_bic_root)
