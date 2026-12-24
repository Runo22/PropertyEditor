#pragma once
#include <map>
#include <sstream>
#include <string>

// Stands in for QSettings or the like.
struct Store
{
    std::map<std::string, std::string> values;

    template <class T>
    T get(const std::string& group, const std::string& key, const T& fallback) const
    {
        const auto it = values.find(group + "/" + key);
        if (it == values.end())
            return fallback;
        std::istringstream in(it->second);
        T v{};
        in >> v;
        return v;
    }
    template <class T>
    void set(const std::string& group, const std::string& key, const T& value)
    {
        std::ostringstream out;
        out << value;
        values[group + "/" + key] = out.str();
    }
};
