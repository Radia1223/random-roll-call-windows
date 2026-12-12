cmake_minimum_required(VERSION 3.16)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_CURRENT_BINARY_DIR)
    message(FATAL_ERROR "请使用独立的构建目录，例如：cmake -S . -B build")
endif()

project(chouxuehao_float LANGUAGES CXX)
if(NOT MINGW)
    message(FATAL_ERROR "需要 Windows MinGW 工具链；交叉编译时请指定 CMAKE_SYSTEM_NAME=Windows 和对应的 C++、RC 编译器。")
endif()
enable_language(RC)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(src_dir "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_library(rollcall_core STATIC src/data.cpp src/admin.cpp)
target_include_directories(rollcall_core PUBLIC "${src_dir}")
target_compile_definitions(rollcall_core PUBLIC UNICODE _UNICODE WINVER=0x0601 _WIN32_WINNT=0x0601)
target_compile_options(rollcall_core PUBLIC
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU>:-finput-charset=UTF-8;-fexec-charset=UTF-8;-fwide-exec-charset=UTF-16LE>")
target_link_libraries(rollcall_core PUBLIC
    gdiplus dwmapi gdi32 user32 comctl32 comdlg32 shlwapi ole32 advapi32 shell32)

add_link_options(-static "$<$<CXX_COMPILER_ID:GNU>:-static-libgcc;-static-libstdc++>")
set_source_files_properties(src/app.rc PROPERTIES
    OBJECT_DEPENDS "${src_dir}/app.ico;${src_dir}/app.manifest")
add_executable(chouxuehao_float WIN32 src/chouxuehao-float.cpp src/app.rc)
target_link_libraries(chouxuehao_float PRIVATE rollcall_core)

include(CTest)
if(BUILD_TESTING)
    set(test_runner "${CMAKE_CURRENT_BINARY_DIR}/run-rollcall-test.cmake")
    file(GENERATE OUTPUT "${test_runner}" CONTENT [=[
cmake_minimum_required(VERSION 3.16)
string(RANDOM LENGTH 16 run_id)
set(work_dir "${CMAKE_CURRENT_BINARY_DIR}/run-${run_id}")
file(MAKE_DIRECTORY "${work_dir}")
get_filename_component(program_name "${program}" NAME)
file(COPY "${program}" DESTINATION "${work_dir}")
execute_process(COMMAND ${emulator} "${work_dir}/${program_name}"
    WORKING_DIRECTORY "${work_dir}" RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "${program_name} 运行失败（${result}）；测试目录：${work_dir}")
endif()
file(REMOVE_RECURSE "${work_dir}")
]=])

    file(GLOB test_sources LIST_DIRECTORIES false CONFIGURE_DEPENDS "${src_dir}/test_*.cpp")
    foreach(test_source IN LISTS test_sources)
        get_filename_component(test_name "${test_source}" NAME_WLE)
        add_executable(${test_name} "${test_source}")
        set_target_properties(${test_name} PROPERTIES WIN32_EXECUTABLE FALSE)
        target_compile_options(${test_name} PRIVATE -UNDEBUG)
        target_link_libraries(${test_name} PRIVATE rollcall_core)

        set(test_dir "${CMAKE_CURRENT_BINARY_DIR}/test-work/${test_name}")
        file(MAKE_DIRECTORY "${test_dir}")
        add_test(NAME ${test_name}
            COMMAND "${CMAKE_COMMAND}" "-Dprogram=$<TARGET_FILE:${test_name}>"
                "-Demulator=${CMAKE_CROSSCOMPILING_EMULATOR}" -P "${test_runner}"
            WORKING_DIRECTORY "${test_dir}")
        set_tests_properties(${test_name} PROPERTIES TIMEOUT 120)
    endforeach()
endif()
