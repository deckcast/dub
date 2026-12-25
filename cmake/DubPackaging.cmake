# SPDX-License-Identifier: GPL-3.0-or-later
# Install rules and CPack settings for the Dub programs. The "*-release" presets in CMakePresets.json
# use them: "cmake --build --preset linux-release" builds, "cpack --preset linux-release" makes the archive.
#
# The archive holds bin/ (the programs and, on Windows, the DLLs of the vcpkg packages and the MSVC run-time
# DLLs), LICENSE and README.md. On macOS the window program is deckcast-dub.app at the top. On Linux the archive
# also holds share/applications, share/icons and share/mime, the menu entry, the app icon and the file types (see
# dc_add_app_icon and dc_add_file_types). The vcpkg toolchain copies the DLLs when X_VCPKG_APPLOCAL_DEPS_INSTALL is ON
# (the windows-release preset sets it). On Linux and macOS the vcpkg triplets are static, thus the programs
# need only the system libraries.
#
# All the rules use the install component "dub", and CPack packs only that component. Thus the install rules of
# the FetchContent dependencies (headers and static libraries) do not go into the archive.
#
# The nightly workflow (.github/workflows/nightly.yml) sets CPACK_PACKAGE_FILE_NAME on the cpack command line,
# so that each nightly archive has the same name and the same download address.

include(GNUInstallDirs)

# On macOS the window program is an app bundle (see dc_add_app_icon), which goes to the top of the archive.
install(TARGETS ${DUB_PROGRAMS}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT dub
  BUNDLE DESTINATION . COMPONENT dub)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/README.md" DESTINATION . COMPONENT dub)

if(WIN32)
  # The MSVC run-time DLLs (vcruntime140.dll and the other files), so that the programs start on a computer
  # without the Visual C++ Redistributable.
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ${CMAKE_INSTALL_BINDIR})
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT dub)
  set(CMAKE_INSTALL_UCRT_LIBRARIES OFF)
  include(InstallRequiredSystemLibraries)
endif()

set(CPACK_PACKAGE_NAME "deckcast-dub")
set(CPACK_PACKAGE_VENDOR "The DeckCast authors")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_VERSION "${DUB_VERSION_FULL}")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/deckcast/dub")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_INSTALL_CMAKE_PROJECTS "${PROJECT_BINARY_DIR};${PROJECT_NAME};dub;/")
set(CPACK_STRIP_FILES ON)
set(CPACK_ARCHIVE_THREADS 0)
if(NOT CPACK_GENERATOR)
  if(WIN32 OR APPLE)
    set(CPACK_GENERATOR ZIP)
  else()
    set(CPACK_GENERATOR TGZ)
  endif()
endif()
include(CPack)
