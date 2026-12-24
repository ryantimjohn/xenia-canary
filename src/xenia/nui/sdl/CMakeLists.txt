add_library(xenia-nui-sdl STATIC)
xe_platform_sources(xenia-nui-sdl ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(xenia-nui-sdl PUBLIC xenia-base xenia-helper-sdl xenia-nui SDL3)
xe_target_defaults(xenia-nui-sdl)
