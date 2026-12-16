# aubio from source, with its own FFT and WAV reader and no other library: for Android, which has
# no packages. The desktop uses the system's; -DF0CRAFT_BUNDLED_AUBIO=ON builds this one there too.
include(FetchContent)
enable_language(C)
FetchContent_Declare(aubio
  URL https://github.com/aubio/aubio/archive/refs/tags/0.4.9.tar.gz
  URL_HASH SHA256=0f09bee62f752d2be3a620966f020e72a027fed6838d7e9389e8305507f12455)
FetchContent_MakeAvailable(aubio)  # it has no CMake files: this only unpacks it
file(GLOB_RECURSE AUBIO_FILES CONFIGURE_DEPENDS ${aubio_SOURCE_DIR}/src/*.c)
add_library(aubio_bundled STATIC ${AUBIO_FILES})
set_target_properties(aubio_bundled PROPERTIES POSITION_INDEPENDENT_CODE ON C_STANDARD 99)
target_compile_options(aubio_bundled PRIVATE -w)
target_compile_definitions(aubio_bundled PRIVATE HAVE_STDLIB_H HAVE_STDIO_H HAVE_MATH_H HAVE_STRING_H HAVE_ERRNO_H HAVE_LIMITS_H
  HAVE_STDARG_H HAVE_C99_VARARGS_MACROS HAVE_WAVREAD HAVE_WAVWRITE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/aubio-include)
file(CREATE_LINK ${aubio_SOURCE_DIR}/src ${CMAKE_BINARY_DIR}/aubio-include/aubio SYMBOLIC)  # <aubio/aubio.h>
target_include_directories(aubio_bundled PRIVATE ${aubio_SOURCE_DIR}/src SYSTEM PUBLIC ${CMAKE_BINARY_DIR}/aubio-include)
target_link_libraries(aubio_bundled PUBLIC m)
add_library(PkgConfig::AUBIO ALIAS aubio_bundled)
set(AUBIO_FOUND TRUE)
