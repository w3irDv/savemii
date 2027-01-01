#pragma once

#include <cstdint>
#include <optional>
#include <utils/TitleUtils.h>

// Who owns the savedata of a title in vWii. An inject has the one of its vWii title

namespace VWiiSave {

    struct Owner {
        uint32_t uid; // the number that this console has given to the title, in /sys/uid.sys
        uint32_t gid; // the one of the TMD of the title
    };

    std::optional<Owner> ownerOf(const Title *title);

} // namespace VWiiSave
