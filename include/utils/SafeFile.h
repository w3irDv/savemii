#pragma once

#include <coreinit/filesystem_fsa.h>
#include <cstdint>
#include <string>
#include <vector>

/// @brief Replaces files that must not be lost, such as the Mii databases. The old ones stay until the new ones are complete
namespace SafeFile {

    struct File {
        std::string path;
        const uint8_t *data;
        size_t size;
        uint32_t owner; // 0 to leave the default owner and mode. In vWii the owner and group of the folder are used instead, if they can be read
        uint32_t group;
        FSMode mode;
    };

    /// @param files the ones that only make sense together, such as a Mii database and its stadio.sav: all of them change, or none
    bool write(const std::vector<File> &files);

} // namespace SafeFile
