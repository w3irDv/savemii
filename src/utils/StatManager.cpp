//#include <coreinit/filesystem_fsa.h>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <savemng.h>
#include <sstream>
#include <sys/stat.h>
#include <utils/AmbientConfig.h>
#include <utils/ConsoleUtils.h>
#include <utils/FSUtils.h>
#include <utils/InProgress.h>
#include <utils/LanguageUtils.h>
#include <utils/StatManager.h>
#include <utils/StringUtils.h>
#include <utils/VWiiSave.h>

//#include <mockWUT.h>

/// @brief The owner of the backup is not used in vWii: each console has other numbers. The right one is already set, or the file stays with 666
static bool apply_mode_in_vwii(const std::string &filepath, uint16_t fsmode) {

    FSAStat fsastat;
    const std::string fsaPath = FSUtils::newlibtoFSA(filepath);
    FSError fserror = FSAGetStat(FSUtils::handle, fsaPath.c_str(), &fsastat);
    if (fserror == FS_ERROR_OK) {
        if (fsastat.owner != StatManager::default_file_stat->uid)
            return true;
        fserror = FSAChangeMode(FSUtils::handle, fsaPath.c_str(), (FSMode) fsmode);
    }
    if (fserror == FS_ERROR_OK)
        return true;
    Console::showMessage(ERROR_CONFIRM, _("Error\n%s\nsetting permissions for\n%s"), FSAGetStatusStr(fserror), filepath.c_str());
    return false;
}

/// @brief If we are applying permissions and the proces fails, the restore can or not be reliable. For SysTtitles is unreiable for sure (Miimaker has special permissions)
/// @return
bool StatManager::apply_stat_file() {

    int permErrors = 0;
    char line[2048];

    std::string message;
    std::string lineString;

    while (fgets(line, sizeof(line), stat_file_handle) != NULL) {
        lineString.assign(line);

        std::string fileType;
        std::string mode;
        std::string owner;
        std::string group;
        std::string quota;

        uint16_t fsmode = 0;
        uint32_t uid = 0;
        uint32_t gid = 0;
        //uint64_t quotasize;

        std::stringstream ss(lineString);

        try {
            getline(ss, fileType, ' ');

            getline(ss, mode, ' ');
            fsmode = static_cast<uint16_t>(std::stoul(mode, nullptr, 16));

            getline(ss, owner, ':');
            uid = static_cast<uint32_t>(std::stoul(owner, nullptr, 16));

            getline(ss, group, ' ');
            gid = static_cast<uint32_t>(std::stoul(group, nullptr, 16));

            getline(ss, quota, ' ');
            //quotasize = static_cast<uint64_t>(std::stoull(quota, nullptr, 16));
        } catch (...) {
            permErrors++;
            Console::showMessage(ERROR_CONFIRM, "Error parsing stat file %s line:\n%s", statFilePath.c_str(), lineString.c_str());
            std::string errorMessage = StringUtils::stringFormat(_("Error setting permissions - Backup/Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), permErrors);
            if (!Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), errorMessage.c_str())) {
                InProgress::abortCopy = true;
                return false;
            }
            continue;
        }

        std::string filename;
        getline(ss, filename, '\n');
        filename = device + filename;

        if (FSUtils::hasParentFolder(filename) || !filename.starts_with(allowed_stat_root)) {
            permErrors++;
            std::string errorMessage = StringUtils::stringFormat(_("Stat file entry points outside the save folder and was skipped (corrupt or malicious backup):\n%s\n\nErrors so far: %d\nDo you want to continue?"), filename.c_str(), permErrors);
            if (!Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), errorMessage)) {
                InProgress::abortCopy = true;
                return false;
            }
            continue;
        }

        bool isCommon = !common_subpath.empty() && filename.find(common_subpath) != std::string::npos;
        if (enable_filtered_stat && !isCommon) {
            if (filename.find(source_profile_subpath) == std::string::npos)
                continue;
            if (needs_profile_translation)
                filename.replace(filename.find(source_profile_subpath), source_profile_subpath.size(), target_profile_subpath);
        }

        FSError fserror;
        if (FSUtils::checkEntry(filename.c_str()) == 0) // we allow partial restores, so may be the file has not been copied
            continue;
        const bool isVWii = filename.starts_with("storage_slcc01:");
        if (!(isVWii ? apply_mode_in_vwii(filename, fsmode) : FSUtils::setOwnerAndMode(uid, gid, (FSMode) fsmode, filename, fserror))) {
            FSAChangeMode(FSUtils::handle, FSUtils::newlibtoFSA(filename).c_str(), (FSMode) 0x666);
            permErrors++;
            std::string errorMessage = StringUtils::stringFormat(_("Error setting permissions - Backup/Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), permErrors);
            if (!Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), errorMessage.c_str())) {
                InProgress::abortCopy = true;
                return false;
            }
        }
    }

    if (ferror(stat_file_handle)) {
        permErrors++;
        Console::showMessage(OK_CONFIRM, _("Error reading stat file\n\n%s\n\n%s"), statFilePath.c_str(), strerror(errno));
        return false;
    }

    return (permErrors == 0);
}

/// @brief If the owner cannot be set, 666 lets the game read the file. Only the first error is shown, see get_error_message()
static bool set_stat_or_666(uint32_t uid, uint32_t gid, uint16_t fsmode, const std::string &filepath) {

    FSError fserror;
    if (FSUtils::setOwnerAndMode(uid, gid, (FSMode) fsmode, filepath, fserror, StatManager::files_with_666 == 0))
        return true;

    FSAChangeMode(FSUtils::handle, FSUtils::newlibtoFSA(filepath).c_str(), (FSMode) 0x666);
    StatManager::files_with_666++;
    return false;
}

std::string StatManager::get_error_message() {

    std::string errorMessage = "\n" + (std::string) _("Error setting permissions");
    if (files_with_666 > 0)
        errorMessage.append("\n" + StringUtils::stringFormat(_("Files with 666 instead of their own permissions: %d"), files_with_666));
    return errorMessage;
}

/// @brief Set opinionated defaults: legacy = {other can also rw, uid:gid as hb}, "new default" = {660, uid=tid,gid=0x400}
/// @param filepath
/// @return
bool StatManager::apply_default_stat(const std::string &filepath) {

    if (use_legacy_stat_cfg) {
        FSAChangeMode(FSUtils::handle, FSUtils::newlibtoFSA(filepath).c_str(), (FSMode) 0x666);
        return true;
    }
    return set_stat_or_666(default_file_stat->uid, default_file_stat->gid, default_file_stat->fsmode, filepath);
}

bool StatManager::apply_default_owner(const std::string &filepath, uint16_t fsmode) {
    return set_stat_or_666(default_file_stat->uid, default_file_stat->gid, fsmode, filepath);
}

/// @brief Open file handle for create file with stat info for savedata folder. If there is any error and the backup file is not created, savemii will revert to the legacy behaviour of setrting 666 permissions ... so a failure is considered a warning
/// @param title
/// @param slot
/// @param replaced_subpaths if only a part of the slot is going to be replaced, the lines of the other profiles are kept
bool StatManager::open_stat_file_for_write(Title *title, int slot, const std::vector<std::string> &replaced_subpaths /*= {}*/) {

    uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;
    bool isUSB = title->noFwImg ? false : title->isTitleOnUSB;
    bool isWii = title->is_Wii || title->noFwImg;
    const std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
    std::string srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, isWii ? "data" : "user");
    const std::string baseDstPath = getDynamicBackupPath(title, slot);

    statFilePath = get_savemii_stat_info_file_path(baseDstPath);

    std::string otherProfiles{};
    if (!replaced_subpaths.empty()) {
        std::ifstream oldStatFile(statFilePath);
        std::string line;
        while (std::getline(oldStatFile, line))
            if (line.find("/user") != std::string::npos && !StringUtils::containsAny(line, replaced_subpaths))
                otherProfiles.append(line + "\n");
    }

    if (!open_stat_file_for_write(baseDstPath))
        return false;

    fputs(otherProfiles.c_str(), stat_file_handle);

    return true;
}

/// @brief Batch backup computes the dst path taking into account a timestamp ... Easier to use this
/// @param statFilePath
/// @return
bool StatManager::open_stat_file_for_write(const std::string &path) {

    statFilePath = get_savemii_stat_info_file_path(path);
    stat_file_handle = fopen(statFilePath.c_str(), "w");

    if (stat_file_handle == NULL) {
        Console::showMessage(ERROR_CONFIRM, _("Error opening file \n%s\n\n%s"), statFilePath.c_str(), strerror(errno));
        enable_get_stat = false;
        unlink(statFilePath.c_str());
        return false;
    }

    enable_get_stat = true;

    fprintf(stat_file_handle, "[STAT EXCEPTIONS FILE]\n");

    return true;
}

bool StatManager::open_stat_file_for_read(Title *title, int slot) {

    uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;
    bool isUSB = title->noFwImg ? false : title->isTitleOnUSB;
    bool isWii = title->is_Wii || title->noFwImg;
    const std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
    std::string srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, isWii ? "data" : "user");
    const std::string baseDstPath = getDynamicBackupPath(title, slot);

    allowed_stat_root = StringUtils::stringFormat("%s/%08x/%08x/", path.c_str(), highID, lowID);

    statFilePath = get_savemii_stat_info_file_path(baseDstPath);

    stat_file_handle = fopen(statFilePath.c_str(), "r");
    if (stat_file_handle == NULL) {
        Console::showMessage(ERROR_CONFIRM, _("Error opening file \n%s\n\n%s"), statFilePath.c_str(), strerror(errno));
        return false;
    }

    char header[64] = {0}; // first line must be the literal [STAT EXCEPTIONS FILE]
    if (fgets(header, sizeof(header), stat_file_handle) != NULL)
        header[strcspn(header, "\r\n")] = '\0';
    if (strcmp(header, "[STAT EXCEPTIONS FILE]") != 0 &&
        strcmp(header, "[STAT EXCEPTIONSFILE]") != 0) { // legacy pre-fix spelling
        fclose(stat_file_handle);
        stat_file_handle = NULL;
        Console::showMessage(ERROR_CONFIRM, _("Invalid or corrupt permission file (bad header). Permissions will not be restored:\n\n%s"), statFilePath.c_str());
        return false;
    }

    return true;
}

bool StatManager::close_stat_file_for_write() {

    enable_get_stat = false;

    bool isIncomplete = ferror(stat_file_handle) != 0;
    bool isClosed = fclose(stat_file_handle) != EOF;
    stat_file_handle = nullptr;
    if (isIncomplete || !isClosed) {
        Console::showMessage(ERROR_CONFIRM, _("Error closing file\n\n%s\n\n%s"), statFilePath.c_str(), strerror(errno));
        unlink(statFilePath.c_str());
        return false;
    }

    return true;
}

bool StatManager::close_stat_file_for_read() {

    bool isClosed = fclose(stat_file_handle) != EOF;
    stat_file_handle = nullptr;
    if (!isClosed) {
        Console::showMessage(ERROR_CONFIRM, _("Error closing file\n\n%s\n\n%s"), statFilePath.c_str(), strerror(errno));
        return false;
    }

    return true;
}

bool StatManager::stat_file_exists(Title *title, int slot) {

    uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;
    bool isUSB = title->noFwImg ? false : title->isTitleOnUSB;
    bool isWii = title->is_Wii || title->noFwImg;
    const std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
    std::string srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, isWii ? "data" : "user");
    const std::string baseDstPath = getDynamicBackupPath(title, slot);

    statFilePath = get_savemii_stat_info_file_path(baseDstPath);

    return (FSUtils::checkEntry(statFilePath.c_str()) == 1);
}

/// @brief Store in stat_file path to files that have fsmod, uid or gid diferent to the default one (640, uid=tid, gid=0x400)
/// @param entryPath
/// @return
bool StatManager::get_stat(const std::string &entryPath) {

    FSAStat fsastat;
    FSMode fsmode;
    FSStatFlags fsstatflags;
    FSError fserror = FSAGetStat(FSUtils::handle, FSUtils::newlibtoFSA(entryPath).c_str(), &fsastat);
    if (fserror != FS_ERROR_OK) {
        Console::showMessage(ERROR_CONFIRM, _("Error getting stat for %s: %s"), entryPath.c_str(), FSAGetStatusStr(fserror));
        return false;
    }
    fsmode = fsastat.mode;
    fsstatflags = fsastat.flags;

    std::string entryType{};
    if ((fsstatflags & FS_STAT_DIRECTORY) != 0)
        entryType.append("D");
    if ((fsstatflags & FS_STAT_QUOTA) != 0)
        entryType.append("Q");
    if ((fsstatflags & FS_STAT_FILE) != 0)
        entryType.append("F");
    if ((fsstatflags & FS_STAT_ENCRYPTED_FILE) != 0)
        entryType.append("E");
    if ((fsstatflags & FS_STAT_LINK) != 0)
        entryType.append("L");
    if (fsstatflags == 0) {
        struct stat path_stat{};
        if (stat(entryPath.c_str(), &path_stat) == 0 && S_ISREG(path_stat.st_mode) != 0)
            entryType.append("0F");
        else
            entryType.append("00");
    }

    std::string path_wo_device = entryPath.substr(entryPath.find_first_of(":") + 1, std::string::npos);

    // only store files that have fsmod, uid or gid diferent to the default one (640, tid, 0x400)
    if ((fsmode != default_file_stat->fsmode) || (fsastat.owner != default_file_stat->uid) || (fsastat.group != default_file_stat->gid)) {
        int ret = fprintf(stat_file_handle, "%s %x %x:%x %llx %s\n", entryType.c_str(), fsmode, fsastat.owner, fsastat.group, fsastat.quotaSize, path_wo_device.c_str());
        if (ret == EOF && ferror(stat_file_handle)) {
            Console::showMessage(ERROR_CONFIRM, _("Error writing stat file\n\n%s"), strerror(errno));
            enable_get_stat = false;
            return false;
        }
    }
    return true;
}


bool StatManager::copy_stat(const std::string &source_file, const std::string &target_file) {
    FSAStat fsastat;
    FSError fserror = FSAGetStat(FSUtils::handle, FSUtils::newlibtoFSA(source_file).c_str(), &fsastat);
    if (fserror != FS_ERROR_OK) {
        Console::showMessage(ERROR_SHOW, "Error opening dir: %s", FSAGetStatusStr(fserror));
        return false;
    }

    return set_stat_or_666(fsastat.owner, fsastat.group, fsastat.mode, target_file);
}


void StatManager::set_default_stat(uint32_t uid, uint32_t gid, uint16_t fsmode) {

    default_file_stat->uid = uid;
    default_file_stat->gid = gid;
    default_file_stat->fsmode = fsmode;
}

void StatManager::unload_statManager() {
    delete default_file_stat;
}

/// @param isBackup the files with the default permissions are not written in the stat file of a backup. If the application has another id than its savedata folder,
/// they are written, because the default of older versions of savemii is the id of the folder
void StatManager::set_default_stat_cfg_for_wiiu_savedata(Title *title, bool isBackup) {

    default_file_stat->uid = isBackup ? title->lowID : title->applicationID();
    default_file_stat->gid = title->groupID;
    default_file_stat->fsmode = 0x660;
}

/// @param isBackup the files with the default permissions are not written in the stat file of a backup. These are the ones that older versions of savemii left in vWii
/// @return false if the title was never started in this console: then it has no owner, and its files need the "legacy" 666
bool StatManager::set_default_stat_cfg_for_vwii_savedata(Title *title, bool isBackup) {

    default_file_stat->uid = AmbientConfig::savemii_title_id;
    default_file_stat->gid = 0x400;
    default_file_stat->fsmode = 0x666;
    if (isBackup)
        return true;

    const std::optional<VWiiSave::Owner> owner = VWiiSave::ownerOf(title);
    if (!owner)
        return false;
    default_file_stat->uid = owner->uid;
    default_file_stat->gid = owner->gid;
    return true;
}


void StatManager::enable_flags_for_restore() {
    files_with_666 = 0;
    enable_set_stat = true;
    enable_get_stat = false;
    enable_copy_stat = false;
}

void StatManager::enable_flags_for_backup() {
    enable_set_stat = false;
    enable_get_stat = true;
    enable_copy_stat = false;
}

void StatManager::enable_flags_for_copy() {
    files_with_666 = 0;
    enable_set_stat = false;
    enable_get_stat = false;
    enable_copy_stat = true;
}

void StatManager::disable_all_flags() {
    enable_set_stat = false;
    enable_get_stat = false;
    enable_copy_stat = false;
    enable_filtered_stat = false;
    needs_profile_translation = false;
}