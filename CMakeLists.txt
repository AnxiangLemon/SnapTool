cmake_minimum_required(VERSION 3.16)
project(SnapTool LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(SnapTool WIN32 src/main.cpp src/resource.rc)

target_compile_definitions(SnapTool PRIVATE UNICODE _UNICODE)
target_link_libraries(SnapTool PRIVATE
    user32
    gdi32
    gdiplus
    shell32
    comdlg32
    dwmapi
    advapi32
)

if(MINGW)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-Oz" SNAPTOOL_HAS_OZ)
    target_compile_options(SnapTool PRIVATE $<IF:$<BOOL:${SNAPTOOL_HAS_OZ}>,-Oz,-Os>
        -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti -Wall -Wextra)
    target_link_options(SnapTool PRIVATE -s -municode -static -static-libgcc -static-libstdc++ -Wl,--gc-sections)
elseif(MSVC)
    target_compile_options(SnapTool PRIVATE /W4 /O1 /GL /Gw /Gy /GR- /EHs-c- /utf-8)
    target_link_options(SnapTool PRIVATE /ENTRY:wWinMainCRTStartup /LTCG /OPT:REF /OPT:ICF)
endif()
