#include <algorithm>
#include <coreinit/filesystem_fsa.h>
#include <dirent.h>
#include <optional>
#include <sys/stat.h>
#include <utils/AccountUtils.h>
#include <utils/DataBin.h>
#include <utils/FSUtils.h>
#include <utils/LanguageUtils.h>
#include <utils/SaveSpace.h>
#include <utils/StringUtils.h>

using SaveSpace::Copy;
using SaveSpace::SD_BLOCK;

namespace {

    constexpr uint64_t WIIU_BLOCK = 8 * 1024;
    constexpr uint64_t VWII_BLOCK = 16 * 1024;
    constexpr uint64_t QUOTA_OVERHEAD = 48 * 1024; // an empty folder has this less than its quota
    constexpr uint64_t META_QUOTA = 0x80000;       // see initializeWiiUTitle
    constexpr uint64_t SIDE_FILES = 5 * SD_BLOCK;  // what savemii adds to a backup, and its folders
    constexpr uint64_t DATA_BIN_HEADERS = 0xf0c0 + 0x80 + 0x340;

    /// @brief How much space a task takes, in the order in which it deletes and copies. An old file is deleted just before its new one is written
    struct Growth {
        int64_t now = 0;
        int64_t worst = 0;
        void add(uint64_t created, uint64_t deleted_before) {
            now += (int64_t) created - (int64_t) deleted_before;
            worst = std::max(worst, now);
        }
        bool fits(uint64_t available) const { return (uint64_t) worst <= available; }
    };

    uint64_t inBlocks(uint64_t bytes, uint64_t block) {
        return (bytes + block - 1) / block * block;
    }

    std::vector<std::string> entriesOf(const std::string &path) {
        std::vector<std::string> entries;
        DIR *dir = opendir(path.c_str());
        if (dir == nullptr)
            return entries;
        while (struct dirent *data = readdir(dir)) {
            const std::string name = data->d_name;
            if (name != "." && name != "..")
                entries.push_back(name);
        }
        closedir(dir);
        return entries;
    }

    /// @param entry_header what each file and folder takes, besides the content of the file
    uint64_t sizeOf(const std::string &path, uint64_t block, uint64_t folder_size = 0, uint64_t entry_header = 0) {
        struct stat st {};
        if (stat(path.c_str(), &st) != 0)
            return 0;
        if (!S_ISDIR(st.st_mode))
            return inBlocks(st.st_size, block) + entry_header;
        uint64_t size = folder_size + entry_header;
        for (const std::string &name : entriesOf(path))
            size += sizeOf(path + "/" + name, block, folder_size, entry_header);
        return size;
    }

    void addFile(Growth &growth, uint64_t bytes, const std::string &target, uint64_t block) {
        struct stat old {};
        const bool isReplaced = stat(target.c_str(), &old) == 0 && !S_ISDIR(old.st_mode);
        growth.add(inBlocks(bytes, block), isReplaced ? inBlocks(old.st_size, block) : 0);
    }

    /// @param target empty if nothing is going to be replaced
    void addAll(Growth &growth, const std::string &source, const std::string &target, uint64_t block) {
        struct stat st {};
        if (stat(source.c_str(), &st) != 0)
            return;
        if (!S_ISDIR(st.st_mode)) {
            addFile(growth, st.st_size, target, block);
            return;
        }
        for (const std::string &name : entriesOf(source))
            if (!FSUtils::isSavemiiFile(name))
                addAll(growth, source + "/" + name, target.empty() ? "" : target + "/" + name, block);
    }

    bool isVWii(const Title *title) {
        return title->is_Wii || title->noFwImg;
    }

    uint64_t blockOf(const Title *title) {
        return isVWii(title) ? VWII_BLOCK : WIIU_BLOCK;
    }

    std::string savePathOf(const Title *title) {
        if (isVWii(title))
            return StringUtils::stringFormat("storage_slcc01:/title/%08x/%08x/data", title->noFwImg ? title->vWiiHighID : title->highID, title->noFwImg ? title->vWiiLowID : title->lowID);
        return StringUtils::stringFormat("%s/usr/save/%08x/%08x/user", title->isTitleOnUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:", title->highID, title->lowID);
    }

    std::optional<uint64_t> freeSpace(const std::string &path) {
        alignas(0x40) uint64_t available = 0;
        if (FSAGetFreeSpaceSize(FSUtils::handle, FSUtils::newlibtoFSA(path).c_str(), &available) != FS_ERROR_OK)
            return std::nullopt;
        return available;
    }

    uint64_t quotaOf(const std::string &path) {
        alignas(0x40) FSAStat fsastat{};
        return FSAGetStat(FSUtils::handle, FSUtils::newlibtoFSA(path).c_str(), &fsastat) == FS_ERROR_OK ? fsastat.quotaSize : 0;
    }

    std::string sizeText(uint64_t bytes, bool round_up) {
        constexpr uint64_t KB = 1024, MB = 1024 * KB;
        if (bytes < MB)
            return StringUtils::stringFormat("%u KB", (unsigned int) ((bytes + (round_up ? KB - 1 : 0)) / KB));
        const unsigned int tenths = (unsigned int) ((bytes * 10 + (round_up ? MB - 1 : 0)) / MB);
        return StringUtils::stringFormat("%u.%u MB", tenths / 10, tenths % 10);
    }

    std::string noSpaceText(const std::string &where, const Growth &growth, uint64_t available) {
        return where + StringUtils::stringFormat(_("\n\nNeeded: %s\nFree: %s"), sizeText(growth.worst, true).c_str(), sizeText(available, false).c_str());
    }

    /// @param growth out of the folders that have a quota, and the quotas of the new ones
    std::string checkStorage(const Title *title, const Growth &growth) {
        std::string folder = savePathOf(title);
        while (FSUtils::checkEntry(folder.c_str()) != 2 && folder.find('/') != std::string::npos)
            folder.erase(folder.rfind('/'));
        const std::optional<uint64_t> available = freeSpace(folder);
        if (!available || growth.fits(*available))
            return "";
        return noSpaceText(StringUtils::stringFormat(_("There is not enough space in %s."), isVWii(title) ? "vWii" : (title->isTitleOnUSB ? "USB" : "NAND")), growth, *available);
    }

    /// @brief title.tmd, or the folder meta, for a title that has never been started
    void addInitialFiles(Growth &growth, const Title *title) {
        if (title->saveInit)
            return;
        const std::string savePath = savePathOf(title);
        if (isVWii(title))
            growth.add(VWII_BLOCK, 0);
        else if (FSUtils::checkEntry((savePath.substr(0, savePath.rfind('/')) + "/meta").c_str()) != 2)
            growth.add(META_QUOTA, 0);
    }

    /// @brief The folders common and the ones of the profiles have a quota, that takes its whole space when it is created
    std::string checkFolders(const Title *title, const std::vector<Copy> &copies, bool wipe_first, bool initializes_title) {
        const uint64_t block = blockOf(title);
        const std::string savePath = savePathOf(title);
        const auto takenBy = [&](const std::string &path) { return std::max(isVWii(title) ? 0 : quotaOf(path), sizeOf(path, block)); };

        Growth storage;
        std::vector<Copy> parts;
        for (const Copy &copy : copies) {
            const bool isWholeSave = copy.target == savePath;
            if (!isWholeSave)
                parts.push_back(copy);
            else
                for (const std::string &name : entriesOf(copy.source))
                    if (!FSUtils::isSavemiiFile(name))
                        parts.push_back({copy.source + "/" + name, savePath + "/" + name});

            if (!wipe_first)
                continue;
            if (!isWholeSave)
                storage.add(0, takenBy(copy.target));
            else
                for (const std::string &name : entriesOf(savePath))
                    storage.add(0, takenBy(savePath + "/" + name));
        }

        std::vector<Copy> withoutQuota;
        for (const Copy &part : parts) {
            const std::string name = part.target.substr(part.target.rfind('/') + 1);
            const bool exists = !wipe_first && FSUtils::checkEntry(part.target.c_str()) == 2;
            uint64_t quota = 0;
            if (!isVWii(title) && FSUtils::checkEntry(part.source.c_str()) == 2)
                quota = exists ? quotaOf(part.target) : (name.starts_with("common") ? title->commonSaveSize : title->accountSaveSize);

            const std::string target = wipe_first ? "" : part.target;
            if (quota == 0) {
                withoutQuota.push_back({part.source, target});
                continue;
            }

            Growth folder;
            addAll(folder, part.source, target, block);
            const std::optional<uint64_t> available = exists ? freeSpace(part.target) : quota - std::min(quota, QUOTA_OVERHEAD);
            if (available && !folder.fits(*available))
                return noSpaceText(StringUtils::stringFormat(_("There is not enough space in the folder '%s' of this title. The console gives it a fixed size."), name.c_str()), folder, *available);
            if (!exists)
                storage.add(quota, 0);
        }
        for (const Copy &part : withoutQuota)
            addAll(storage, part.source, part.target, block);
        if (initializes_title)
            addInitialFiles(storage, title);
        return checkStorage(title, storage);
    }

    std::string checkDataBin(const Title *title, const std::string &data_bin, bool wipe_first) {
        const std::string savePath = savePathOf(title);
        Growth growth;
        if (wipe_first)
            growth.add(0, sizeOf(savePath, blockOf(title)));
        for (const DataBin::s_file &file : DataBin::get_files(data_bin.c_str()))
            addFile(growth, file.size, wipe_first ? "" : savePath + "/" + file.name, blockOf(title));
        addInitialFiles(growth, title);
        return checkStorage(title, growth);
    }

    /// @param check has a parameter: true if the target is wiped first
    template<typename Check>
    std::string orSuggestWipe(const Check &check, bool wipe_first) {
        std::string reason = check(wipe_first);
        if (!reason.empty() && !wipe_first && check(true).empty())
            reason.append(_("\n\nbeware: if you haven't done it, try to wipe savedata before restoring"));
        return reason;
    }

    /// @brief The same folders that the tasks copy for each value of source_user, in the same order
    std::vector<Copy> getCopies(const std::string &source, const std::string &target, int8_t source_user, const std::string &source_profile, const std::string &target_profile, bool common) {
        if (source_user == -1)
            return {{source, target}};
        std::vector<Copy> copies;
        if (common)
            copies.push_back({source + "/common", target + "/common"});
        if (source_user > -1)
            copies.push_back({source + "/" + source_profile, target + "/" + target_profile});
        return copies;
    }

    std::string getSourceProfile(int8_t source_user, eAccountSource accountSource) {
        if (source_user < 0)
            return "";
        return accountSource == USE_WIIU_PROFILES ? AccountUtils::getWiiUAccPID(source_user) : AccountUtils::getVolAccPID(source_user);
    }

    std::string getTargetProfile(int8_t source_user, int8_t wiiu_user) {
        return source_user < 0 ? "" : AccountUtils::getWiiUAccPID(wiiu_user);
    }

} // namespace

uint64_t SaveSpace::sizeOnSD(const std::string &path) {
    return sizeOf(path, SD_BLOCK, SD_BLOCK);
}

static std::string checkSDGrowth(const Growth &growth) {
    const std::optional<uint64_t> available = freeSpace("/vol/external01");
    if (!available || growth.fits(*available))
        return "";
    return noSpaceText(_("There is not enough space on the SD."), growth, *available);
}

std::string SaveSpace::checkSD(uint64_t needed, uint64_t replaced) {
    Growth growth;
    growth.add(needed, replaced);
    return checkSDGrowth(growth);
}

std::string SaveSpace::checkSD(const std::vector<Copy> &copies) {
    Growth growth;
    growth.add(SIDE_FILES, 0);
    for (const Copy &copy : copies)
        if (FSUtils::checkEntry(copy.source.c_str()) != 0)
            growth.add(sizeOnSD(copy.source), sizeOnSD(copy.target));
    return checkSDGrowth(growth);
}

std::string SaveSpace::checkNewFile(const std::string &path, uint64_t size) {
    const bool isOnSD = path.starts_with("fs:"), isOnVWii = path.starts_with("storage_slcc01:");
    Growth growth;
    growth.add(inBlocks(size, isOnSD ? SD_BLOCK : (isOnVWii ? VWII_BLOCK : WIIU_BLOCK)), 0);
    if (isOnSD)
        return checkSDGrowth(growth);
    const std::optional<uint64_t> available = freeSpace(path.substr(0, path.find_last_of('/')));
    if (!available || growth.fits(*available))
        return "";
    return noSpaceText(StringUtils::stringFormat(_("There is not enough space in %s."), isOnVWii ? "vWii" : (path.starts_with("storage_mlc01:") ? "NAND" : "USB")), growth, *available);
}

std::string SaveSpace::checkConsole(Title *title, const std::vector<Copy> &copies, bool wipe_first) {
    return orSuggestWipe([&](bool wipe) { return checkFolders(title, copies, wipe, true); }, wipe_first);
}

std::string SaveSpace::checkBackup(Title *title, uint8_t slot, int8_t source_user, bool common, eBackupFormat backup_format, eSlotType slot_type, eAccountSource accountSource) {
    const std::string source = savePathOf(title), target = getBackupPath(title, slot, slot_type);
    if (backup_format == DATA_BIN) // the old files of the slot, or the data.bin of the private folder, are deleted when the new one is complete
        return checkSD(inBlocks(sizeOf(source, 0x40, 0, 0x80) + DATA_BIN_HEADERS, SD_BLOCK) + SIDE_FILES, slot_type == PRIVATE_SLOT ? 0 : sizeOnSD(target + "/data.bin"));

    const std::string profile = getSourceProfile(source_user, accountSource);
    return checkSD(getCopies(source, target, source_user, profile, profile, common));
}

std::string SaveSpace::checkRestore(Title *title, uint8_t slot, int8_t source_user, int8_t wiiu_user, bool common, eBackupFormat backup_format, eSlotType slot_type, bool wipe_first) {
    const std::string source = getBackupPath(title, slot, slot_type);
    if (backup_format == DATA_BIN)
        return orSuggestWipe([&](bool wipe) { return checkDataBin(title, source + "/data.bin", wipe); }, wipe_first);
    const std::string profile = getSourceProfile(source_user, USE_SD_OR_STORAGE_PROFILES);
    std::vector<Copy> copies = getCopies(source, savePathOf(title), source_user, profile, getTargetProfile(source_user, wiiu_user), common);
    if (common && source_user != -1)
        copies.front().source = source + "/" + getCommonFolderOfSlot(source, profile);
    return checkConsole(title, copies, wipe_first);
}

std::string SaveSpace::checkCopy(Title *title, Title *target_title, int8_t source_user, int8_t wiiu_user, bool common, eAccountSource accountSource, bool wipe_first) {
    const std::vector<Copy> copies = getCopies(savePathOf(title), savePathOf(target_title), source_user, getSourceProfile(source_user, accountSource), getTargetProfile(source_user, wiiu_user), common);
    const bool isOtherDevice = title != target_title; // a copy to another profile does not initialize the title
    return orSuggestWipe([&](bool wipe) { return checkFolders(target_title, copies, wipe, isOtherDevice); }, wipe_first);
}
