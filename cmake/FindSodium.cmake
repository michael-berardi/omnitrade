# Cross-platform libsodium finder (macOS Homebrew, Linux apt/pkg-config, Windows vcpkg)
if(TARGET Sodium::Sodium)
    return()
endif()

# 1. Try vcpkg / CMake config package (Windows vcpkg provides unofficial-sodium)
find_package(unofficial-sodium CONFIG QUIET)
if(TARGET unofficial-sodium::sodium)
    add_library(Sodium::Sodium ALIAS unofficial-sodium::sodium)
    set(Sodium_FOUND TRUE)
    return()
endif()

# 2. Try pkg-config (macOS Homebrew, Linux apt libsodium-dev)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_SODIUM QUIET libsodium)
endif()

find_path(Sodium_INCLUDE_DIR
    NAMES sodium.h
    HINTS
        ${PC_SODIUM_INCLUDEDIR}
        ${PC_SODIUM_INCLUDE_DIRS}
        /opt/homebrew/include
        /usr/local/include
        /usr/include
)

if(PQ_STATIC_DEPS)
    set(_pq_sodium_names libsodium.a sodium libsodium)
else()
    set(_pq_sodium_names sodium libsodium)
endif()
find_library(Sodium_LIBRARY
    NAMES ${_pq_sodium_names}
    HINTS
        ${PC_SODIUM_LIBDIR}
        ${PC_SODIUM_LIBRARY_DIRS}
        /opt/homebrew/lib
        /usr/local/lib
        /usr/lib
)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(Sodium
    REQUIRED_VARS Sodium_LIBRARY Sodium_INCLUDE_DIR
    VERSION_VAR PC_SODIUM_VERSION
)

if(Sodium_FOUND AND NOT TARGET Sodium::Sodium)
    add_library(Sodium::Sodium UNKNOWN IMPORTED)
    set_target_properties(Sodium::Sodium PROPERTIES
        IMPORTED_LOCATION "${Sodium_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${Sodium_INCLUDE_DIR}"
    )
endif()
