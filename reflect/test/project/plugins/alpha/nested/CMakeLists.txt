add_library(nested MODULE nested.cpp)
target_link_libraries(nested PRIVATE reflect::module)
