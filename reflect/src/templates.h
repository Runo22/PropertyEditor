#pragma once
// User templates (inja, a Jinja look-alike) over the JSON model: docs/templates.md.

#include "model_json.h"

#include <string>
#include <vector>

namespace reflectgen
{
    // Reads the {# reflect ... #} comment a template starts with and allows the keys
    // it lists. Call it before analyze(). Reports a mistake itself; false then.
    bool loadTemplateHeader(const std::string& file);

    // Renders `model` with the template. A mistake in the template, or an error()
    // it raises about the reflected code, is reported at its source line; false then.
    // Adds the template and everything it includes to `deps`.
    bool renderTemplate(const std::string& file, const Json& model, std::string& out, std::vector<std::string>& deps);
} // namespace reflectgen
