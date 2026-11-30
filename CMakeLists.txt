cmake_minimum_required(VERSION 3.20)
project(GTA5Optimizer LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

include(FetchContent)
find_package(Threads REQUIRED)

set(RAGEKIT_BUILD_CLI ON CACHE BOOL "" FORCE)
set(RAGEKIT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(RAGEKIT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(RAGEKIT_BUILD_RENDER OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    ragekit
    GIT_REPOSITORY https://github.com/RatPrez/ragekit.git
    GIT_TAG v0.3.1
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(ragekit)

add_executable(GTA5Optimizer src/main.cpp)
target_link_libraries(GTA5Optimizer PRIVATE ragekit::ragekit)

if(WIN32)
    add_executable(GTA5OptimizerGUI WIN32 src/gui.cpp)
    target_link_libraries(GTA5OptimizerGUI PRIVATE
        comctl32
        comdlg32
        shell32
        ole32
        user32
        gdi32
        Threads::Threads
    )
    target_compile_definitions(GTA5OptimizerGUI PRIVATE
        UNICODE
        _UNICODE
        _WIN32_WINNT=0x0601
    )
else()
    message(STATUS "GTA5OptimizerGUI is a native Windows application and is only built on Windows.")
endif()
