add_executable(app main.cpp)
target_link_libraries(app PRIVATE ${CMAKE_DL_LIBS})
target_include_directories(app PRIVATE . ../shared)
if(CASE STREQUAL "no_owner")
    reflect_generate(app)
else()
    # Headers of a folder without a module of its own: the app takes them.
    reflect_generate(app DIRS . ../shared RULES settings names)
endif()
add_dependencies(app alpha beta nested recorder)
target_compile_definitions(app PRIVATE ALPHA="$<TARGET_FILE:alpha>" BETA="$<TARGET_FILE:beta>" NESTED="$<TARGET_FILE:nested>"
                                       RECORDER="$<TARGET_FILE:recorder>")
