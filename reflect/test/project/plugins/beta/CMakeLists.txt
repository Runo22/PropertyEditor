add_library(beta MODULE beta.cpp)
reflect_generate(beta RULES inventory report BATCH_SIZE 1)
