project(MICRORTU C)

file(GLOB_RECURSE MICRORTU_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
)

add_library(MICRORTU STATIC
    ${MICRORTU_SOURCES}
)


target_include_directories(MICRORTU PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(MICRORTU PRIVATE
    "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>"
)