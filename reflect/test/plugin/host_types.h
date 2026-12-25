#pragma once
#include <string>

// A component of the host that plugins know as well.
struct HostThing
{
    std::string text = "long enough to be allocated on the heap by std::string";
};
