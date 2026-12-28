# Converts Java, Xbox 360 and PS3 worlds to Legacy Console Edition worlds. See main.cpp.
# The console part is je2be (GPL-3.0) in the version of the Emerald team, downloaded when configuring.
cmake_minimum_required(VERSION 3.28)
project(MultiLCEWorldConverter C CXX)

include(FetchContent)
set(JE2BE_CORE_LCE_ONLY ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF)
find_package(ZLIB REQUIRED)

FetchContent_Declare(je2be
    URL https://github.com/LCE-Hub/je2be-emerald/archive/734e9e04535d6ec99d14045c1aef08135b7deeb0.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP OFF
    EXCLUDE_FROM_ALL)

if(MSVC)
    add_compile_options(/utf-8 /Zc:__cplusplus /Zc:preprocessor /bigobj /EHsc)
    add_compile_definitions(NOMINMAX)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
FetchContent_MakeAvailable(je2be)

add_executable(${PROJECT_NAME}
    main.cpp
    ConsoleSave.cpp
    ConsoleSave.h
    ItemNumbers.h
    Items.cpp
    Items.h
    SimilarBlocks.cpp
    SimilarBlocks.h
    emerald/JavaConverter.cpp
    emerald/Java/BlockMapping.cpp
    emerald/Java/Chunk.cpp
    emerald/Java/LevelDat.cpp
    emerald/Java/Nbt.cpp
    emerald/Java/Region.cpp
)
set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "multilce_worldconverter")
target_include_directories(${PROJECT_NAME} PRIVATE . emerald ${je2be_SOURCE_DIR}/src)
target_link_libraries(${PROJECT_NAME} PRIVATE je2be ZLIB::ZLIB)
