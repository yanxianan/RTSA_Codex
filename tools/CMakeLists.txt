# Offline diagnostic tools. They link rtsa_core only, so they build without
# Qt and can be cross-compiled for the target rootfs as a single binary.

add_executable(rtsa_frame_tool frame_tool.cpp)

target_link_libraries(rtsa_frame_tool PRIVATE rtsa_core)

if(MSVC)
    target_compile_options(rtsa_frame_tool PRIVATE /W4)
    if(RTSA_ENABLE_WARNINGS_AS_ERRORS)
        target_compile_options(rtsa_frame_tool PRIVATE /WX)
    endif()
else()
    target_compile_options(rtsa_frame_tool PRIVATE -Wall -Wextra -Wpedantic)
    if(RTSA_ENABLE_WARNINGS_AS_ERRORS)
        target_compile_options(rtsa_frame_tool PRIVATE -Werror)
    endif()
endif()

install(TARGETS rtsa_frame_tool RUNTIME DESTINATION bin)

# The tool is meant to be copied to a board or run from any shell, so keep the
# MinGW runtime statically linked instead of relying on PATH / DLL deployment.
if(MINGW)
    target_link_options(rtsa_frame_tool PRIVATE -static)
endif()
