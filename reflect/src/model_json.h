#pragma once
// The model as JSON (docs/model.md): what --model writes, what a template sees
// and what a COMMAND rule reads.

#include "model.h"

#include <nlohmann/json.hpp>

namespace reflectgen
{
    using Json = nlohmann::json;

    constexpr int kModelSchema = 1; // raised when a key changes its meaning or goes away

    Json modelJson(const Module& m, const std::string& target);

    // The models of several headers as one, for a rule that runs once per target.
    // Headers that reflect nothing are left out. False if one is not a model.
    bool mergeModels(const std::vector<Json>& models, const std::string& target, Json& out);

    std::string dumpModel(const Json& j);
} // namespace reflectgen
