cmake_minimum_required(VERSION 3.22)
project(rnnoise_jni C CXX)
file(GLOB RN_SRC rnnoise/src/*.c)
# download_model.sh fetches both rnnoise_data.c and rnnoise_data_little.c; they
# define the same symbols, so only the full model is linked.
list(FILTER RN_SRC EXCLUDE REGEX "dump_|write_weights|demo|train|rnnoise_data_little")
add_library(rnnoise_jni SHARED rnnoise_jni.cpp ${RN_SRC})
target_include_directories(rnnoise_jni PRIVATE rnnoise/include rnnoise/src shim)
target_compile_options(rnnoise_jni PRIVATE -O3)
