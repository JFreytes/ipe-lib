cmake_minimum_required(VERSION 3.21)

cmake_policy(SET CMP0091 NEW)
project(IpeLibraryCppPrototype VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Xml Concurrent)

add_library(ipe_library_cpp_core
    src/Core.cpp
)
set_target_properties(ipe_library_cpp_core PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

target_include_directories(ipe_library_cpp_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

target_link_libraries(ipe_library_cpp_core
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Xml
)

add_library(ipe_library_cpp_ui src/LibraryWindow.cpp assets/branding.qrc)
set_target_properties(ipe_library_cpp_ui PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
target_compile_definitions(ipe_library_cpp_ui PRIVATE IPE_LIBRARY_VERSION="${PROJECT_VERSION}")
target_link_libraries(ipe_library_cpp_ui PUBLIC ipe_library_cpp_core Qt6::Widgets Qt6::Concurrent)

add_executable(ipe_library_cpp_application src/Main.cpp)
if(WIN32)
    target_sources(ipe_library_cpp_application PRIVATE assets/ipe-library.rc)
    target_include_directories(ipe_library_cpp_application PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/assets")
endif()
set_target_properties(ipe_library_cpp_application PROPERTIES
    WIN32_EXECUTABLE TRUE
    OUTPUT_NAME IpeLibraryCore
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>/resources"
)

if(WIN32)
    add_executable(ipe_library_cpp_launcher src/Launcher.cpp assets/ipe-library.rc)
    target_include_directories(ipe_library_cpp_launcher PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/assets")
    target_link_libraries(ipe_library_cpp_launcher PRIVATE shell32)
    set_target_properties(ipe_library_cpp_launcher PROPERTIES
        WIN32_EXECUTABLE TRUE
        OUTPUT_NAME IpeLibrary
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()

target_link_libraries(ipe_library_cpp_application
    PRIVATE
        ipe_library_cpp_ui
)
