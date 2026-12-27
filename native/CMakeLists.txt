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
target_link_options(caramelui PRIVATE -Wl,-z,max-page-size=16384)
target_link_libraries(caramelui dl log)
