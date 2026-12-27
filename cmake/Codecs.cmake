include(FetchContent)
# Ogg Opus decoding for the measurement engine. All three are BSD-3-Clause, pinned to release commits.
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(BUILD_TESTING OFF)
set(INSTALL_DOCS OFF)
set(INSTALL_PKG_CONFIG_MODULE OFF)
set(INSTALL_CMAKE_PACKAGE_MODULE OFF)
set(OPUS_BUILD_TESTING OFF)
set(OPUS_BUILD_PROGRAMS OFF)
set(OPUS_STATIC_RUNTIME ON)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF)
FetchContent_Declare(ogg GIT_REPOSITORY https://github.com/xiph/ogg.git GIT_TAG e1774cd77f471443541596e09078e78fdc342e4f)
FetchContent_Declare(opus GIT_REPOSITORY https://github.com/xiph/opus.git GIT_TAG ddbe48383984d56acd9e1ab6a090c54ca6b735a6)
# opusfile's own build files are not used; SOURCE_SUBDIR names a folder without a CMakeLists.txt.
FetchContent_Declare(opusfile GIT_REPOSITORY https://github.com/xiph/opusfile.git GIT_TAG a55c164e9891a9326188b7d4d216ec9a88373739
    SOURCE_SUBDIR cmake-not-used)
FetchContent_MakeAvailable(ogg opus opusfile)

add_library(sfim_opusfile STATIC
    ${opusfile_SOURCE_DIR}/src/info.c
    ${opusfile_SOURCE_DIR}/src/internal.c
    ${opusfile_SOURCE_DIR}/src/opusfile.c
    ${opusfile_SOURCE_DIR}/src/stream.c)
target_include_directories(sfim_opusfile PUBLIC ${opusfile_SOURCE_DIR}/include)
target_link_libraries(sfim_opusfile PUBLIC ogg opus)
