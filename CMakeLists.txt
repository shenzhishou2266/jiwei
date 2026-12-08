cmake_minimum_required(VERSION 3.24)

project(jiwei VERSION 1.0.0 LANGUAGES C CXX)

# 版本号的唯一真源就是上面这一行（ADR-0143）。构建期生成两处派生物：
#   1. AppVersion.h：应用启动时 setApplicationVersion，关于页只读它；
#   2. app.rc：exe 资源的 FileVersion / ProductVersion（三段 + 固定第四段 0）。
set(JIWEI_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${JIWEI_GENERATED_DIR}")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/app/src/version/AppVersion.h.in"
               "${JIWEI_GENERATED_DIR}/AppVersion.h" @ONLY)
include_directories("${JIWEI_GENERATED_DIR}")

# 本项目依赖 MSVC 版 Qt（msvc2022_64）与 Rust MSVC 目标静态库，MinGW/GCC 无法链接。
# CLion 等 IDE 若不慎使用自带 MinGW 工具链，在此直接给出可操作的提示。
if(NOT MSVC)
    message(FATAL_ERROR
        "需要 MSVC 工具链（当前为 ${CMAKE_CXX_COMPILER_ID}）。\n"
        "原因：Qt 为 msvc2022_64 构建、Rust 为 MSVC 目标，MinGW/GCC 无法与它们链接。\n"
        "CLion 设置方法：\n"
        "  1) Settings → Build, Execution, Deployment → Toolchains 添加 Visual Studio（自动检测）；\n"
        "  2) Settings → Build, Execution, Deployment → CMake → 启用 CMakePresets.json 并选择 win-release（或 win-debug）；\n"
        "  3) 重新加载 CMake 项目（Reload CMake Project）。")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 源文件为 UTF-8（含中文注释），MSVC 在 936 代码页下需显式指定
add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
# 单目标内的多个源文件并行编译：VS 生成器默认一个工程里的 TU 是串行的，`jiwei` 目标有
# 约 250 个源文件，这一条决定全量构建是按一个核跑还是按所有核跑（/MP 会按 CPU 数起 cl.exe）。
add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/MP>)

# ---------- Qt 路径解析 ----------
# 优先级：缓存变量 JIWEI_QT_PATH > 环境变量 JIWEI_QT_PATH > 常见安装位置自动探测（取最新版本）
if(NOT DEFINED JIWEI_QT_PATH AND DEFINED ENV{JIWEI_QT_PATH})
    set(JIWEI_QT_PATH $ENV{JIWEI_QT_PATH})
endif()

if(NOT DEFINED JIWEI_QT_PATH)
    foreach(_root "C:/Qt" "D:/Qt" "D:/SOFTWAREprogram/Qt")
        if(EXISTS ${_root})
            file(GLOB _qt_kits "${_root}/6.*/msvc*_64")
            if(_qt_kits)
                list(SORT _qt_kits)
                list(REVERSE _qt_kits)
                list(GET _qt_kits 0 JIWEI_QT_PATH)
                break()
            endif()
        endif()
    endforeach()
endif()

if(NOT DEFINED JIWEI_QT_PATH)
    message(FATAL_ERROR
        "未找到 Qt 6 安装目录，请任选其一：\n"
        "  1) cmake -D JIWEI_QT_PATH=D:/SOFTWAREprogram/Qt/6.9.3/msvc2022_64 ...\n"
        "  2) 设置环境变量 JIWEI_QT_PATH\n"
        "  3) 将 Qt 安装到 C:/Qt 或 D:/SOFTWAREprogram/Qt 下（自动探测）")
endif()

list(APPEND CMAKE_PREFIX_PATH ${JIWEI_QT_PATH})
message(STATUS "Qt path: ${JIWEI_QT_PATH}")

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Multimedia MultimediaWidgets Svg Test Concurrent Network)

# C++ 侧单元测试（app/tests/）。此前 app/ 没有任何测试目标——app/src 约 380KB C++ 全靠
# cargo test 覆盖不到，只能靠离屏截图 + 几何文本核对。测试目标从这里开始。
enable_testing()

# ---------- Rust FFI 静态库 ----------
find_program(CARGO_EXECUTABLE cargo REQUIRED)

set(JIWEI_RUST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/rust)
set(JIWEI_RUST_LIB ${JIWEI_RUST_DIR}/target/release/jiwei_ffi_c.lib)

add_custom_target(jiwei_rust_ffi ALL
    COMMAND "${CARGO_EXECUTABLE}" build --release
    BYPRODUCTS "${JIWEI_RUST_LIB}"
    WORKING_DIRECTORY "${JIWEI_RUST_DIR}"
    COMMENT "cargo build --release (jiwei FFI static lib)"
    VERBATIM
)

add_subdirectory(app)
