# For projects that build the shim with Gradle/CMake instead of native/build.sh.
#
#   externalNativeBuild {
#     cmake { path "path/to/BedrockCaramelUI/native/CMakeLists.txt" }
#   }
#
# Produces libcaramelui.so, which dlopens libgadget.so from its own directory.
cmake_minimum_required(VERSION 3.18)
project(caramelui C)

add_library(caramelui SHARED caramelui_loader.c)

target_compile_options(caramelui PRIVATE -Wall -Wextra -Werror -fvisibility=hidden)
# No liblog: logging goes through dlsym() so a restricted namespace cannot make
# the library fail to load. --no-undefined turns any missed dependency into a
# build error instead of a device-side dlopen failure.
# as-needed: the Android toolchain adds -lm to the standard libraries, and an
# unused NEEDED entry is one more thing a hostile namespace can trip over.
target_link_options(caramelui PRIVATE -Wl,-z,max-page-size=16384 -Wl,--no-undefined -Wl,--as-needed)
target_link_libraries(caramelui dl)
