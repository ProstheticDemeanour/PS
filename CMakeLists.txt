cmake_minimum_required(VERSION 3.24)

project(psc LANGUAGES CXX)

include(FetchContent)
find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(psc 
	src/Core/psc.cpp
	src/Core/command_registry.cpp
	src/Commands/vi_command.cpp
	src/Commands/transmission_command.cpp
	src/Commands/rpc_command.cpp
	src/Commands/cable_command.cpp
	src/Core/line_service.cpp
	src/Core/rpc_frame.cpp
	src/Core/rpc_server.cpp
	src/Core/rpc_methods.cpp

)

target_include_directories(psc
PRIVATE
	src/CommandHeaders
	src/CoreHeaders
	src/LineHeaders
	src/CableHeaders

)

FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    FIND_PACKAGE_ARGS 3.11)          # uses a system install first (CMake >= 3.24)
FetchContent_MakeAvailable(nlohmann_json)

target_link_libraries(psc PRIVATE nlohmann_json::nlohmann_json Threads::Threads)

if(MSVC)
    target_compile_options(psc PRIVATE /W4)
else()
    target_compile_options(psc PRIVATE -Wall -Wextra)
endif()