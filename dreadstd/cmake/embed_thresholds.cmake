# Embeds bench/thresholds.txt as a constexpr byte array.
#
# `xxd -i` writes `unsigned char k_thresholds_text[]`, which is mutable data: a `constexpr` parser
# cannot read it, because constant evaluation sees only constant expressions. The only
# transformation applied here is adding `constexpr`, so the committed table is parsed by the
# compiler and a malformed row fails the build rather than a benchmark run.
#
# The byte type stays `unsigned char`: `char` is signed on the targets this repository builds for,
# and a byte above 0x7f would be a narrowing conversion in the initializer.
#
# Invoked from CMakeLists.txt: cmake -DXXD_EXECUTABLE=... -DBENCH_THRESHOLDS=...
# -DBENCH_THRESHOLDS_INC=... -P cmake/embed_thresholds.cmake

foreach(variable XXD_EXECUTABLE BENCH_THRESHOLDS BENCH_THRESHOLDS_INC)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "embed_thresholds: ${variable} is not set")
    endif()
endforeach()

set(raw "${BENCH_THRESHOLDS_INC}.raw")
execute_process(COMMAND "${XXD_EXECUTABLE}" -i -n k_thresholds_text "${BENCH_THRESHOLDS}" "${raw}"
                RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "embed_thresholds: xxd failed with ${result}")
endif()

file(READ "${raw}" content)
string(REPLACE "unsigned char k_thresholds_text[]" "constexpr unsigned char k_thresholds_text[]"
               content "${content}")
string(REPLACE "unsigned int k_thresholds_text_len" "constexpr unsigned int k_thresholds_text_len"
               content "${content}")
file(WRITE "${BENCH_THRESHOLDS_INC}" "${content}")
file(REMOVE "${raw}")
