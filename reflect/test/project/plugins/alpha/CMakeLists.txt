# The whole integration of a plugin: link reflect::module.
add_library(alpha MODULE src/alpha.cpp)
target_link_libraries(alpha PRIVATE reflect::module)
target_include_directories(alpha PRIVATE src)

# A target of its own below: its headers are not alpha's.
add_subdirectory(nested)
# unused/ has a CMakeLists.txt that is not part of the build: nobody's headers.
