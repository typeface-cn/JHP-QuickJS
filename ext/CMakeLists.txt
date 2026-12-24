cmake_minimum_required(VERSION 3.20)

# Every extension is a self contained shared object that exports
# jhp_module_entry() - the same idea as PHP's ext/ directory.

set(JHP_EXT_TARGETS "")

foreach(ext apcu mbstring demo mysqli mail)
    add_library(jhp_${ext} MODULE ${ext}/${ext}.c)
    target_link_libraries(jhp_${ext} PRIVATE jhp_shared)
    target_include_directories(jhp_${ext} PRIVATE ${CMAKE_SOURCE_DIR}/include)
    set_target_properties(jhp_${ext} PROPERTIES
        PREFIX ""
        OUTPUT_NAME "jhp_${ext}"
        POSITION_INDEPENDENT_CODE ON)
    if(WIN32)
        # MSVC classifies a MODULE library as RUNTIME, MinGW as LIBRARY: set
        # both so the dll always lands in bin/ext next to the runtime
        set_target_properties(jhp_${ext} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/ext"
            RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/ext"
            RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/ext"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/ext"
            LIBRARY_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/ext"
            LIBRARY_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/ext")
    else()
        set_target_properties(jhp_${ext} PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/ext")
    endif()
    list(APPEND JHP_EXT_TARGETS jhp_${ext})
endforeach()

# mysqli speaks the wire protocol itself, so it needs nothing but the sockets
# library that ships with the platform
if(WIN32 AND TARGET jhp_mysqli)
    target_link_libraries(jhp_mysqli PRIVATE ws2_32)
endif()
if(WIN32 AND TARGET jhp_mail)
    target_link_libraries(jhp_mail PRIVATE ws2_32)
endif()

message(STATUS "JHP extensions: ${JHP_EXT_TARGETS}")
