# Its headers are in include/, with everybody's. A pattern says which are its own.
add_library(recorder MODULE recorder.cpp)
target_include_directories(recorder PRIVATE ../../include)
reflect_generate(recorder HEADERS ../../include/plugins/**/recorder*.hpp RULES fields)
