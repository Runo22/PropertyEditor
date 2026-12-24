add_library(statics STATIC statics.cpp Statics.h)
target_link_libraries(statics PRIVATE reflect::module)
