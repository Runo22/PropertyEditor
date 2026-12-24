#pragma once
#include <reflect/Reflect.h>

#include <string>
#include <vector>

namespace app
{
    enum class REFLECT(noregister) Theme { Light, Dark PROP(label = "Dark (default)") };

    // Only for the project's own templates: noregister keeps it out of the registration.
    struct REFLECT(noregister, all, settings = "Viewer") ViewerSettings
    {
        PROP(key = "render/quality") int quality = 80;
        double scale = 1.5;
        std::string lastFile;
        PROP(nosave) int frame = 0;
        PROP(setter = setVolume) int getVolume() const { return volume_; }
        void setVolume(int v) { volume_ = v; }

    private:
        int volume_ = 5;
    };
}
