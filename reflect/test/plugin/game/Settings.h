#pragma once
#include <reflect/Reflect.h>
#include <cstdint>
#include <string>

// The settings of a plugin: a plain struct. The host's settings window knows nothing of
// it but what RTTR says.
namespace game
{
    struct REFLECT(editable, meta.group = "Output/Flight Recorder") RecorderSettings
    {
        PROP(label = "Address", meta.validator = "ip")
        std::string address = "127.0.0.1";

        PROP(label = "Rate", min = 10, max = 100, step = 5, units = "Hz")
        std::uint8_t rate = 50;

        PROP(label = "Player", tooltip = "Opens a finished recording", editor = "file")
        std::string player;

        std::string unlisted; // no PROP, no setting
    };
}
