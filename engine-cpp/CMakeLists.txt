cmake_minimum_required(VERSION 3.22)
project(halmos_engine VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(HALMOS_WERROR "Treat warnings as errors" OFF)
option(HALMOS_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(HALMOS_BUILD_DAEMON "Build halmosd (requires libpq and hiredis)" ON)

add_compile_options(-Wall -Wextra -Wpedantic -Wshadow)
if(HALMOS_WERROR)
  add_compile_options(-Werror)
endif()
if(HALMOS_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
endif()

# Pure judging core: no I/O dependencies, fully unit-tested.
add_library(halmos_core STATIC
  src/sha256.cpp
  src/json.cpp
  src/expr.cpp
  src/equiv.cpp
  src/ted.cpp
  src/elommr.cpp
  src/params.cpp
  src/solvers.cpp
  src/judge.cpp
  src/proof_parse.cpp
  src/poly.cpp
  src/lp.cpp
  src/proof_check.cpp
  src/proof_infer.cpp
  src/rules.cpp
  src/geometry.cpp
  src/reader.cpp
)
target_include_directories(halmos_core PUBLIC src)
target_compile_definitions(halmos_core PUBLIC HALMOS_VERSION="${PROJECT_VERSION}")

enable_testing()
add_executable(halmos_tests
  tests/test_main.cpp
  tests/test_core.cpp
  tests/test_expr.cpp
  tests/test_ted.cpp
  tests/test_elommr.cpp
  tests/test_params.cpp
  tests/test_judge.cpp
  tests/test_proof.cpp
  tests/test_check.cpp
  tests/test_corpus.cpp
)
target_link_libraries(halmos_tests PRIVATE halmos_core)
target_compile_definitions(halmos_tests
  PRIVATE HALMOS_CORPUS="${CMAKE_CURRENT_SOURCE_DIR}/tests/corpus.txt")
add_test(NAME unit COMMAND halmos_tests)

# Proof checker benchmark (not a test): timings and report fingerprints.
add_executable(halmos_bench tests/bench_proofs.cpp)
target_link_libraries(halmos_bench PRIVATE halmos_core)

if(HALMOS_BUILD_DAEMON)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(PQ REQUIRED IMPORTED_TARGET libpq)
  pkg_check_modules(HIREDIS REQUIRED IMPORTED_TARGET hiredis)
  find_package(Threads REQUIRED)
  add_executable(halmosd src/main.cpp src/db.cpp src/queue.cpp)
  target_link_libraries(halmosd PRIVATE halmos_core PkgConfig::PQ PkgConfig::HIREDIS Threads::Threads)
  install(TARGETS halmosd RUNTIME DESTINATION bin)
endif()
