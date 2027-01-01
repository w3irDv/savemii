#pragma once

#include <cstdint>
#include <savemng.h>
#include <string>
#include <vector>

/// @brief Tells if what a task is going to write fits. To be asked before the task changes anything, also before a wipe.
/// The functions that return a text give the reason why it does not fit. It is empty if it fits, or if the console does not say how much space is free
namespace SaveSpace {

    constexpr int NO_SPACE = 2048; // error code of a task that has not started
    constexpr uint64_t SD_BLOCK = 32 * 1024;

    struct Copy {
        std::string source;
        std::string target;
    };

    std::string checkBackup(Title *title, uint8_t slot, int8_t source_user, bool common, eBackupFormat backup_format, eSlotType slot_type, eAccountSource accountSource);
    std::string checkRestore(Title *title, uint8_t slot, int8_t source_user, int8_t wiiu_user, bool common, eBackupFormat backup_format, eSlotType slot_type, bool wipe_first);
    std::string checkCopy(Title *title, Title *target_title, int8_t source_user, int8_t wiiu_user, bool common, eAccountSource accountSource, bool wipe_first);

    /// @brief For tasks that delete the old folders before they copy the new ones
    std::string checkSD(const std::vector<Copy> &copies);
    std::string checkSD(uint64_t needed, uint64_t replaced);
    /// @brief For tasks that copy to the savedata of a title, over the files that it has or after wiping the target
    std::string checkConsole(Title *title, const std::vector<Copy> &copies, bool wipe_first);

    /// @brief For a file that is written next to the old one, which is deleted later
    std::string checkNewFile(const std::string &path, uint64_t size);

    /// @brief What a file, or a folder and all that it has, takes on the SD, where each one uses whole blocks
    uint64_t sizeOnSD(const std::string &path);

} // namespace SaveSpace
