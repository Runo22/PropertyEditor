#include <plugins/output/recorder_settings.hpp>
#include <reflect/Runtime.h>

#ifdef _WIN32
#define API extern "C" __declspec(dllexport)
#else
#define API extern "C" __attribute__((visibility("default")))
#endif

const char* fields(const recorder::Settings*); // written by the rule "fields"

API const char* plugin_fields() { return fields(nullptr); }
