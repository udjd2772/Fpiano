include(FetchContent)
# zlib (zlib licence) inflates the XML inside Kontakt 1-4 instruments. Its own build files are not used.
FetchContent_Declare(zlib GIT_REPOSITORY https://github.com/madler/zlib.git GIT_TAG 51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf
    SOURCE_SUBDIR cmake-not-used)
FetchContent_MakeAvailable(zlib)
add_library(sfim_zlib STATIC)
foreach(source adler32 compress crc32 deflate inffast inflate inftrees trees zutil)
    target_sources(sfim_zlib PRIVATE ${zlib_SOURCE_DIR}/${source}.c)
endforeach()
target_include_directories(sfim_zlib SYSTEM PUBLIC ${zlib_SOURCE_DIR})
if(UNIX)
    target_compile_definitions(sfim_zlib PRIVATE HAVE_UNISTD_H)
endif()
