#include "utils/CustomTypes.h"
#include "utils/FSUtils.h"
#include <BackupSetList.h>
#include <Metadata.h>
#include <algorithm>
#include <climits>
#include <coreinit/filesystem_fsa.h>
#include <dirent.h>
#include <fstream>
#include <memory>
#include <nn/act/client_cpp.h>
#include <savemng.h>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
#include <utils/AccountUtils.h>
#include <utils/AmbientConfig.h>
#include <utils/ConsoleUtils.h>
#include <utils/DataBin.h>
#include <utils/EscapeFAT32Utils.h>
#include <utils/LanguageUtils.h>
#include <utils/SaveSpace.h>
#include <utils/StatManager.h>
#include <utils/StringUtils.h>

//#define DEBUG
#ifdef DEBUG
#include <whb/log.h>
#include <whb/log_udp.h>
#endif

const uint32_t metaOwnerId = 0x100000f6;
const uint32_t metaGroupId = 0x400;

const char *backupPath = "fs:/vol/external01/wiiu/backups";
const char *batchBackupPath = "fs:/vol/external01/wiiu/backups/batch"; // Must be "backupPath/batch"  ~ backupSetListRoot
const char *loadiineSavePath = "fs:/vol/external01/wiiu/saves";
const char *legacyBackupPath = "fs:/vol/external01/savegames";

//static char *p1;

//#define MOCK
//#define MOCKALLBACKUP
#ifdef MOCK
// number of times the function will return a failed operation
int f_FSUtils::copyDir = 1;
// TODO FSUtils::checkEntry is called from main to initialize title list
// so the approach of globally mock it to test restores cannot be used
//int f_FSUtils::checkEntry = 3;
int f_FSUtils::removeDir = 1;
//unlink will fail if false
bool unlink_c = true;
bool unlink_b = true;
#endif

std::string getSlotFormatType(Title *title, uint8_t slot) {
    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;

    if (isSGMGXSlot(title, slot))
        return "L"; // LegacyBackup
    else {
        std::string idBasedPath = StringUtils::stringFormat("%s%s%08x%08x", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), highID, lowID);
        if (FSUtils::checkEntry(idBasedPath.c_str()) == 2) //hilo dir already exists
            return "H";
        else
            return "T";
    }
}

/// @brief Slot 255 of a vWii title is the backup of SaveGame Manager GX, which is not in any backup set
bool isSGMGXSlot(Title *title, uint8_t slot) {
    return (title->highID & 0xFFFFFFF0) == 0x00010000 && slot == 255 && BackupSetList::currentBackupSetList->isRootBackupSet();
}

std::string getDynamicBackupPath(Title *title, uint8_t slot) {

    if (isSGMGXSlot(title, slot))
        return getDynamicBackupBasePathSGMGX(title);
    else {
        std::string game_backup_base_path = getDynamicBackupBasePath(title);
        return StringUtils::stringFormat("%s/%u", game_backup_base_path.c_str(), slot);
    }
}

/// @brief slot-independent part of the path, checking if title users title-name or hex-id folder convention
/// @param title
/// @return
std::string getDynamicBackupBasePath(Title *title) {

    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;

    std::string idBasedPath = StringUtils::stringFormat("%s%s%08x%08x", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), highID, lowID);

    if (FSUtils::checkEntry(idBasedPath.c_str()) == 2) //hilo dir already exists
        return StringUtils::stringFormat("%s%s%08x%08x", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), highID, lowID);
    else
        return StringUtils::stringFormat("%s%s%s", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), title->titleNameBasedDirName);
}


/// @brief slot-independent part of the path for legacy (=savegame manager gx) backups
/// @param title
/// @return
std::string getDynamicBackupBasePathSGMGX(Title *title) {

    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;

    return StringUtils::stringFormat("%s/%08x%08x", legacyBackupPath, highID, lowID); // LegacyBackup
}

std::string getBatchBackupPath(Title *title, uint8_t slot, const std::string &datetime) {

    return StringUtils::stringFormat("%s/%s/%s/%u", batchBackupPath, datetime.c_str(), title->titleNameBasedDirName, slot);
}

std::string getBatchBackupPathRoot(const std::string &datetime) {
    return StringUtils::stringFormat("%s/%s", batchBackupPath, datetime.c_str());
}

std::string getBatchBackupPathRoot(const std::string &backupSet_path_prefix, const std::string &datetime) {
    return StringUtils::stringFormat("%s/%s/%s", backupPath, backupSet_path_prefix.c_str(), datetime.c_str());
}

// SD wii SaveData manager backup path in /private/wii/title
std::string getPrivateSavedataSlot(Title *title) {
    return StringUtils::stringFormat("fs:/vol/external01/private/wii/title/%s", title->is_Inject ? title->vWiiInjectProductCode : title->productCode);
}

// get backupPath for savemiis wether in savemii slot or in wii private sd slot
std::string getBackupPath(Title *title, uint8_t slot, eSlotType slot_type) {

    switch (slot_type) {
        case SAVEMII_SLOT:
            return getDynamicBackupPath(title, slot);
            break;
        case PRIVATE_SLOT:
            return getPrivateSavedataSlot(title);
            break;
    }
    return std::string("UNKNOWN"); // CANNOT_HAPPEN
}


bool checkIfProfileExistsInWiiUAccounts(const char *name) {
    bool exists = false;
    uint32_t probablePersistentID = 0;
    probablePersistentID = strtoul(name, nullptr, 16);
    if (probablePersistentID != 0 && probablePersistentID != ULONG_MAX) {
        for (int i = 0; i < AccountUtils::getWiiUAccn(); i++) {
            if ((uint32_t) probablePersistentID == AccountUtils::getWiiUAcc()[i].pID) {
                exists = true;
                break;
            }
        }
    }
    return exists;
}

bool getLoadiineGameSaveDir(char *out, const char *productCode, const char *titleName, const uint32_t highID, const uint32_t lowID) {
    DIR *dir = opendir(loadiineSavePath);

    if (dir == nullptr) {
        Console::showMessage(ERROR_CONFIRM, _("Error opening source dir\n\n%s\n\n%s"), loadiineSavePath, strerror(errno));
        Console::showMessage(ERROR_SHOW, _("Failed to open Loadiine game save directory."));
        return false;
    }


    std::string escapedTitleName{};
    const std::string titleNameStr{titleName};
    Escape::convertToFAT32ASCIICompliant(titleNameStr, escapedTitleName);
    const std::string code{productCode};
    const std::string titleID = StringUtils::stringFormat("[%08x%08x]", highID, lowID);

    // the name of a title can be part of the name of another one
    enum { NOT_FOUND, HAS_THE_NAME, SAME_NAME, HAS_THE_ID } best = NOT_FOUND;
    std::string bestFolder{};
    struct dirent *data;
    while ((data = readdir(dir)) != nullptr) {
        if ((data->d_type & DT_DIR) == 0)
            continue;
        const std::string folder{data->d_name};
        auto has = [&folder](const std::string &text) { return folder.find(text) != std::string::npos; };
        auto match = NOT_FOUND;
        if (has(titleID) || (!code.empty() && has("[" + code)))
            match = HAS_THE_ID;
        else if (folder == escapedTitleName)
            match = SAME_NAME;
        else if ((!code.empty() && has(code)) || (!escapedTitleName.empty() && has(escapedTitleName)))
            match = HAS_THE_NAME;
        if (match > best) {
            best = match;
            bestFolder = folder;
        }
    }
    closedir(dir);

    if (best != NOT_FOUND) {
        snprintf(out, PATH_SIZE, "%s/%s", loadiineSavePath, bestFolder.c_str());
        return true;
    }

    Console::showMessage(ERROR_SHOW, _("Loadiine game folder not found."));

    snprintf(out, PATH_SIZE, "%s/%s [%s]", loadiineSavePath, escapedTitleName.c_str(), productCode);

    return false;
}

/// @brief Look for v\d folders under gamePath and insters the number in versionList. First element is always 0 ("no version").
/// @param versionList
/// @param gamePath
/// @return false if gamePath cannot be read
bool getLoadiineSaveVersionList(std::vector<unsigned int> &versionList, const char *gamePath) {
    versionList.assign(1, 0);

    DIR *dir = opendir(gamePath);

    if (dir == nullptr) {
        Console::showMessage(ERROR_CONFIRM, _("Error opening source dir\n\n%s\n\n%s"), gamePath, strerror(errno));
        Console::showMessage(ERROR_SHOW, _("Loadiine game folder not found."));
        return false;
    }

    struct dirent *data;
    while (versionList.size() < 256 && (data = readdir(dir)) != nullptr)
        if (((data->d_type & DT_DIR) != 0) && (data->d_name[0] == 'v')) {
            const unsigned int version_number = strtoul((data->d_name) + 1, nullptr, 10);
            if (version_number != 0 && StringUtils::stringFormat("v%u", version_number) == data->d_name)
                versionList.push_back(version_number);
        }
    std::sort(versionList.begin(), versionList.end());

    closedir(dir);
    return true;
}

bool isSlotEmpty(Title *title, uint8_t slot, eSlotType slot_type /* = SAVEMII_SLOT*/) {
    std::string path;
    path = getBackupPath(title, slot, slot_type);
    int ret = FSUtils::checkEntry(path.c_str());
    return ret <= 0;
}

bool isSlotEmpty(Title *title, uint8_t slot, const std::string &batchDatetime) {
    std::string path;
    path = getBatchBackupPath(title, slot, batchDatetime);
    int ret = FSUtils::checkEntry(path.c_str());
    return ret <= 0;
}

bool isSlotEmptyInTitleNameBasedPath(Title *title, uint8_t slot) {
    std::string path;
    path = StringUtils::stringFormat("%s%s%s", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), title->titleNameBasedDirName) + "/" + std::to_string(slot);
    int ret = FSUtils::checkEntry(path.c_str());
    return ret <= 0;
}

static int getEmptySlot(Title *title) {
    for (int i = 0; i < 256; i++)
        if (isSlotEmpty(title, i))
            return i;
    return -1;
}

static int getEmptySlot(Title *title, const std::string &batchDatetime) {
    for (int i = 0; i < 256; i++)
        if (isSlotEmpty(title, i, batchDatetime))
            return i;
    return -1;
}

static int getEmptySlotInTitleNameBasedPath(Title *title) {
    for (int i = 0; i < 256; i++)
        if (isSlotEmptyInTitleNameBasedPath(title, i))
            return i;
    return -1;
}


/// @brief
/// @param title check if a given profile (in nand/usb or loaddine) has user data
/// @param inSD
/// @param iine
/// @param user
/// @param slot
/// @param version
/// @return
bool hasProfileSave(Title *title, bool inSD, bool iine, const char *user, uint8_t slot, int version, bool loadiine_savedata_mode, const char *game_backup_base_path) {
    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;
    if (highID == 0 || lowID == 0)
        return false;
    char srcPath[PATH_SIZE];

    if (!inSD) {
        char path[PATH_SIZE];
        strcpy(path, (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
        snprintf(srcPath, PATH_SIZE, "%s/%08x/%08x/%s/%s", path, highID, lowID, "user", user);

    } else {
        if (!iine) {
            snprintf(srcPath, PATH_SIZE, "%s/%u/%s", game_backup_base_path, slot, user);
        } else {
            char gamePath[PATH_SIZE];
            if (version != 0)
                snprintf(gamePath, PATH_SIZE, "%s/v%u", game_backup_base_path, version);
            else
                snprintf(gamePath, PATH_SIZE, "%s", game_backup_base_path);


            if (loadiine_savedata_mode == LOADIINE_SHARED_SAVEDATA)
                snprintf(srcPath, PATH_SIZE, "%.1000s/u", gamePath);
            else
                snprintf(srcPath, PATH_SIZE, "%.1000s/%.20s", gamePath, user);
        }
    }
    if (FSUtils::checkEntry(srcPath) == 2)
        if (!FSUtils::folderEmpty(srcPath))
            return true;
    return false;
}

bool hasCommonSave(Title *title, bool inSD, bool iine, uint8_t slot, int version, bool loadiine_savedata_mode, const char *game_backup_base_path) {
    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;
    bool isWii = title->is_Wii;
    if (isWii)
        return false;

    std::string srcPath;
    if (!inSD) {
        char path[PATH_SIZE];
        strcpy(path, (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
        srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s/common", path, highID, lowID, "user");
    } else {
        if (!iine) {
            srcPath = StringUtils::stringFormat("%s/%u/common", game_backup_base_path, slot);
        } else {
            srcPath.assign(game_backup_base_path);
            if (version != 0)
                srcPath.append(StringUtils::stringFormat("/v%u", version));
            if (loadiine_savedata_mode == LOADIINE_SHARED_SAVEDATA)
                srcPath.append("/c");
            else
                srcPath.append("/common");
        }
    }
    if (FSUtils::checkEntry(srcPath.c_str()) == 2)
        if (!FSUtils::folderEmpty(srcPath.c_str()))
            return true;
    return false;
}

/// @brief check it there is content under the savedata root. If checking backups, it assumes that vWii titles in slot 255 follow SGMGX convention, if no backup set is in use. Injects use their own slot 255
/// @param title
/// @param inSD
/// @param slot
/// @param game_backup_base_path
/// @return
bool hasSavedata(Title *title, bool inSD, uint8_t slot, const char *game_backup_base_path) {

    uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;
    bool isUSB = title->noFwImg ? false : title->isTitleOnUSB;
    bool isWii = title->is_Wii || title->noFwImg;
    std::string srcPath;

    if (!inSD) {
        const std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
        srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, isWii ? "data" : "user");
    } else {
        if (isSGMGXSlot(title, slot))
            srcPath = getDynamicBackupBasePathSGMGX(title);
        else
            srcPath = StringUtils::stringFormat("%s/%u", game_backup_base_path, slot);
    }

    if (FSUtils::checkEntry(srcPath.c_str()) == 2)
        if (!FSUtils::folderEmptyIgnoreSavemii(srcPath.c_str()))
            return true;
    return false;
}

/// @brief Tells the user why a task does not start
/// @param no_space empty if it fits, see SaveSpace
static bool fits(const Title *title, const std::string &no_space) {
    if (no_space.empty())
        return true;
    Console::showMessage(ERROR_CONFIRM, "%s\n\n%s\n\n%s", title->shortName, no_space.c_str(), _("Nothing has been changed."));
    return false;
}

int copySavedataToOtherDevice(Title *title, Title *titleb, int8_t source_user, int8_t wiiu_user, bool common, bool interactive /*= true*/, eAccountSource accountSource /*= USE_WIIU_PROFILES*/) {
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::immediateAbort = false;
    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = COPY_TO_OTHER_DEVICE;
    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;
    uint32_t highIDb = titleb->highID;
    uint32_t lowIDb = titleb->lowID;
    bool isUSBb = titleb->isTitleOnUSB;

    std::string path = (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save");
    std::string pathb = (isUSBb ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save");
    std::string srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, "user");
    std::string dstPath = StringUtils::stringFormat("%s/%08x/%08x/%s", pathb.c_str(), highIDb, lowIDb, "user");
    std::string srcCommonPath = srcPath + "/common";
    std::string dstCommonPath = dstPath + "/common";

    if (interactive) {
        if (!Console::promptConfirm(ST_WARNING, _("Are you sure?")))
            return -1;
        if (!fits(titleb, SaveSpace::checkCopy(title, titleb, source_user, wiiu_user, common, accountSource, false)))
            return SaveSpace::NO_SPACE;
        if (!FSUtils::folderEmpty(dstPath.c_str())) {
            int slotb = getEmptySlot(titleb);
            // backup is always of allusers
            if (slotb < 0) {
                if (!Console::promptConfirm(ST_WARNING, _("There is no empty slot to back up the current savedata first.\n\nContinue without a backup?")))
                    return -1;
            } else if (Console::promptConfirm(ST_YES_NO, _("Backup current savedata first to next empty slot?"))) {
                if (!(backupSavedata(titleb, slotb, -1, true, FILES, SAVEMII_SLOT, accountSource, _("pre-copyToOtherDev backup")) == 0)) {
                    Console::showMessage(ERROR_SHOW, _("Backup Failed - Restore aborted !!"));
                    return -1;
                }
            }
        }
    }

    if (!FSUtils::createFolderUnlocked(dstPath)) {
        Console::showMessage(ERROR_SHOW, _("Copy failed."));
        return 16;
    }

    bool doBase;
    bool doCommon;
    bool singleUser = false;

    switch (source_user) {
        case -3: // not posible
            Console::showMessage(ERROR_SHOW, _("source_user=-3 is not allowed for this task"));
            if (FSUtils::removeDir(dstPath))
                unlink(dstPath.c_str());
            return -1;
            break;
        case -2: // no user
            doBase = false;
            doCommon = common;
            break;
        case -1: // allusers
            doBase = true;
            doCommon = false;
            break;
        default: // source_user = 0 .. n
            doBase = true;
            doCommon = common;
            singleUser = true;

            if (accountSource == USE_WIIU_PROFILES)
                srcPath.append(StringUtils::stringFormat("/%s", AccountUtils::getWiiUAccPID(source_user)));
            else
                srcPath.append(StringUtils::stringFormat("/%s", AccountUtils::getVolAccPID(source_user)));
            dstPath.append(StringUtils::stringFormat("/%s", AccountUtils::getWiiUAccPID(wiiu_user)));
            break;
    }

    StatManager::enable_flags_for_copy();

    std::string errorMessage{};
    if (doCommon) {
        FSAMakeQuota(FSUtils::handle, FSUtils::newlibtoFSA(dstCommonPath).c_str(), 0x666, titleb->commonSaveSize);
        if (!FSUtils::copyDir(srcCommonPath, dstCommonPath, NOFAT32_TRANSLATION, ENABLE_STAT_MANAGER)) {
            errorMessage = _("Error copying common savedata.");
            errorCode = 1;
        }
    }

    if (doBase) {
        if (singleUser) {
            FSAMakeQuota(FSUtils::handle, FSUtils::newlibtoFSA(dstPath).c_str(), 0x666, titleb->accountSaveSize);
            ;
        } else {
            FSUtils::FSAMakeQuotaFromDir(srcPath.c_str(), dstPath.c_str(), titleb->accountSaveSize, titleb->commonSaveSize);
        }
        InProgress::copyErrorsCounter = 0; // judge the base copy independently of a preceding common-copy error
        InProgress::promptedErrorsCounter = 0;
        if (!FSUtils::copyDir(srcPath, dstPath, NOFAT32_TRANSLATION, ENABLE_STAT_MANAGER)) {
            errorMessage = ((errorMessage.size() == 0) ? "" : (errorMessage + "\n")) + ((source_user == -1) ? _("Error copying savedata.")
                                                                                                            : _("Error copying profile savedata."));
            errorCode += 2;
        }
    }

    if (StatManager::files_with_666 > 0) {
        errorCode += 64;
        errorMessage.append(StatManager::get_error_message());
    }

    if (!titleb->saveInit) {

        if (initializeWiiUTitle(titleb, errorMessage, errorCode))
            goto restoreSaveinfo;
        else
            goto flush_volume;
    }

restoreSaveinfo:
    updateSaveinfo(titleb, source_user, wiiu_user, COPY_TO_OTHER_DEVICE, 0, title, errorMessage, errorCode);

flush_volume:
    FSUtils::flushVol(dstPath);

    if (errorCode != 0) {
        errorMessage = StringUtils::stringFormat(_("%s\nCopy failed."), title->shortName) + "\n\n" + errorMessage;
        Console::showMessage(ERROR_CONFIRM, "%s", errorMessage.c_str());
    }
    return errorCode;
}

static bool isSameProfile(int8_t source_user, int8_t wiiu_user, eAccountSource accountSource) {
    const char *source = (accountSource == USE_WIIU_PROFILES) ? AccountUtils::getWiiUAccPID(source_user) : AccountUtils::getVolAccPID(source_user);
    return strcmp(source, AccountUtils::getWiiUAccPID(wiiu_user)) == 0;
}

int copySavedataToOtherProfile(Title *title, int8_t source_user, int8_t wiiu_user, bool interactive /*= true*/, eAccountSource accountSource /*= USE_WIIU_PROFILES*/) {
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::immediateAbort = false;
    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = PROFILE_TO_PROFILE;
    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;

    std::string path = (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save");
    std::string basePath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, "user");

    if (isSameProfile(source_user, wiiu_user, accountSource)) {
        Console::showMessage(ERROR_SHOW, _("At least two profiles are needed to Copy/Move To OtherProfile."));
        return -1;
    }

    if (interactive) {
        if (!Console::promptConfirm(ST_WARNING, _("Are you sure?")))
            return -1;
        if (!fits(title, SaveSpace::checkCopy(title, title, source_user, wiiu_user, SKIP_COMMON, accountSource, false)))
            return SaveSpace::NO_SPACE;
        if (!FSUtils::folderEmpty(basePath.c_str())) {
            int slot = getEmptySlot(title);
            // backup is always of allusers
            if (slot < 0) {
                if (!Console::promptConfirm(ST_WARNING, _("There is no empty slot to back up the current savedata first.\n\nContinue without a backup?")))
                    return -1;
            } else if (Console::promptConfirm(ST_YES_NO, _("Backup current savedata first to next empty slot?"))) {
                if (!(backupSavedata(title, slot, -1, true, FILES, SAVEMII_SLOT, accountSource, _("pre-copySavedataToOtherProfile backup")) == 0)) {
                    Console::showMessage(ERROR_SHOW, _("Backup Failed - Replicate aborted !!"));
                    return -1;
                }
            }
        }
    }


    std::string srcPath;
    if (accountSource == USE_WIIU_PROFILES)
        srcPath = basePath + StringUtils::stringFormat("/%s", AccountUtils::getWiiUAccPID(source_user));
    else
        srcPath = basePath + StringUtils::stringFormat("/%s", AccountUtils::getVolAccPID(source_user));

    std::string dstPath = basePath + StringUtils::stringFormat("/%s", AccountUtils::getWiiUAccPID(wiiu_user));

    std::string errorMessage{};

    StatManager::enable_flags_for_copy();

    FSAMakeQuota(FSUtils::handle, FSUtils::newlibtoFSA(dstPath).c_str(), 0x666, title->accountSaveSize);
    if (!FSUtils::copyDir(srcPath, dstPath, NOFAT32_TRANSLATION, ENABLE_STAT_MANAGER)) {
        errorMessage = _("Error copying profile savedata.");
        errorCode = 1;
        goto flush_volume;
    }

    if (StatManager::files_with_666 > 0) {
        errorCode += 64;
        errorMessage.append(StatManager::get_error_message());
    }

    updateSaveinfo(title, source_user, wiiu_user, PROFILE_TO_PROFILE, 0, title, errorMessage, errorCode);

flush_volume:
    FSUtils::flushVol(dstPath);

    if (errorCode != 0) {
        errorMessage = StringUtils::stringFormat(_("%s\nCopy profile failed."), title->shortName) + "\n\n" + errorMessage;
        Console::showMessage(ERROR_CONFIRM, "%s", errorMessage.c_str());
    }
    return errorCode;
}

int moveSavedataToOtherProfile(Title *title, int8_t source_user, int8_t wiiu_user, bool interactive /*= true*/, eAccountSource accountSource /*= USE_WIIU_PROFILES*/) {
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::immediateAbort = false;
    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = MOVE_PROFILE;
    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;

    std::string path = (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save");
    std::string basePath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, "user");

    if (isSameProfile(source_user, wiiu_user, accountSource)) {
        Console::showMessage(ERROR_SHOW, _("At least two profiles are needed to Copy/Move To OtherProfile."));
        return -1;
    }

    if (interactive) {
        if (!Console::promptConfirm(ST_WARNING, _("Are you sure?")))
            return -1;
        if (!FSUtils::folderEmpty(basePath.c_str())) {
            int slot = getEmptySlot(title);
            // backup is always of allusers
            if (slot < 0) {
                if (!Console::promptConfirm(ST_WARNING, _("There is no empty slot to back up the current savedata first.\n\nContinue without a backup?")))
                    return -1;
            } else if (Console::promptConfirm(ST_YES_NO, _("Backup current savedata first to next empty slot?"))) {
                if (!(backupSavedata(title, slot, -1, true, FILES, SAVEMII_SLOT, accountSource, _("pre-moveSavedataToOtherProfile backup")) == 0)) {
                    Console::showMessage(ERROR_SHOW, _("Backup Failed - Replicate aborted !!"));
                    return -1;
                }
            }
        }
    }

    std::string srcPath;
    if (accountSource == USE_WIIU_PROFILES)
        srcPath = basePath + StringUtils::stringFormat("/%s", AccountUtils::getWiiUAccPID(source_user));
    else
        srcPath = basePath + StringUtils::stringFormat("/%s", AccountUtils::getVolAccPID(source_user));

    std::string dstPath = basePath + StringUtils::stringFormat("/%s", AccountUtils::getWiiUAccPID(wiiu_user));

    std::string errorMessage{};
    // savedata could have already been moved in a previous try, and then the target user has the only copy
    if (FSUtils::checkEntry(srcPath.c_str()) != 2) {
        errorMessage = StringUtils::stringFormat(_("Error opening source dir\n\n%s\n\n%s"), srcPath.c_str(), strerror(ENOENT));
        errorCode = 4;
        goto flush_volume;
    }

    if (FSUtils::checkEntry(dstPath.c_str()) == 2) {
        if (wipeSavedata(title, wiiu_user, false, false, USE_WIIU_PROFILES) != 0) {
            errorMessage = StringUtils::stringFormat(_("Error deleting savedata folder\n%s"), dstPath.c_str());
            errorCode = 1;
        }
    }

    if (errorCode == 0) {
        if (rename(srcPath.c_str(), dstPath.c_str()) != 0) {
            errorMessage = StringUtils::stringFormat(_("Unable to rename folder \n'%s'to\n'%s'\n\n%s\n\nPlease restore the backup, fix errors and try again"), srcPath.c_str(), dstPath.c_str(), strerror(errno));
            errorCode = 2;
            goto flush_volume;
        }
        if (InProgress::totalSteps > 1) { // It's so fast that is unnecessary ...
            InProgress::input->read();
            if (InProgress::input->get(ButtonState::HOLD, Button::L) && InProgress::input->get(ButtonState::HOLD, Button::MINUS)) {
                InProgress::abortTask = true;
            }
        }
        updateSaveinfo(title, source_user, wiiu_user, MOVE_PROFILE, 0, title, errorMessage, errorCode);
    }

flush_volume:
    FSUtils::flushVol(dstPath);

    if (errorCode != 0) {
        errorMessage = StringUtils::stringFormat(_("%s\nMove profile failed."), title->shortName) + "\n\n" + errorMessage;
        if (interactive)
            Console::showMessage(OK_CONFIRM, "%s", errorMessage.c_str());
        else
            Console::showMessage(ERROR_SHOW, "%s", errorMessage.c_str());
    }
    return errorCode;
}

std::string getNowDate() {
    OSCalendarTime now;
    OSTicksToCalendarTime(OSGetTime(), &now);
    return StringUtils::stringFormat("%02d/%02d/%d %02d:%02d", now.tm_mday, ++now.tm_mon, now.tm_year, now.tm_hour, now.tm_min);
}

std::string getNowDateForFolder() {
    OSCalendarTime now;
    OSTicksToCalendarTime(OSGetTime(), &now);
    return StringUtils::stringFormat("%04d-%02d-%02dT%02d%02d%02d", now.tm_year, ++now.tm_mon, now.tm_mday,
                                     now.tm_hour, now.tm_min, now.tm_sec);
}

void writeMetadata(Title *title, uint8_t slot, bool isUSB, const std::string &tag, int backup_health, eBackupFormat backup_format) {
    Metadata *metadataObj = new Metadata(title, slot);
    metadataObj->setTag(tag);
    metadataObj->setBackupFormat(backup_format);
    metadataObj->setBackupHealth(backup_health);
    metadataObj->set(getNowDate(), isUSB);
    delete metadataObj;
}

void writeMetadata(Title *title, uint8_t slot, const std::string &source, const std::string &tag, int backup_health, eBackupFormat backup_format) {
    Metadata *metadataObj = new Metadata(title, slot);
    metadataObj->setTag(tag);
    metadataObj->setBackupFormat(backup_format);
    metadataObj->setBackupHealth(backup_health);
    metadataObj->set(getNowDate(), source);
    delete metadataObj;
}

/**
 * @brief Called from emulator_2_savemii, to create a minimal title savemii metainfo
 * 
 * @param path 
 * @param source 
 * @param batchDatetime 
 * @param tag 
 * @param backup_format 
 */
void writeMetadata(uint32_t highID, uint32_t lowID, const std::string title_name, const std::string path, const std::string &source, const std::string serialId, const std::string &batchDatetime, const std::string &tag, int backup_health, eBackupFormat backup_format) {
    Metadata *metadataObj = new Metadata(path);
    metadataObj->setTag(tag);
    metadataObj->setBackupFormat(backup_format);
    metadataObj->setLowID(lowID);
    metadataObj->setHighID(highID);
    metadataObj->setDate(batchDatetime);
    metadataObj->setStorage(source);
    metadataObj->setSerialId(serialId);
    metadataObj->setTitleName(title_name);
    metadataObj->setBackupHealth(backup_health);
    metadataObj->write();
    delete metadataObj;
}

void writeMetadata(Title *title, uint8_t slot, bool isUSB, const std::string &batchDatetime, const std::string &tag, int backup_health, eBackupFormat backup_format) {
    Metadata *metadataObj = new Metadata(title, slot, batchDatetime);
    metadataObj->setTag(tag);
    metadataObj->setBackupFormat(backup_format);
    metadataObj->setBackupHealth(backup_health);
    metadataObj->set(getNowDate(), isUSB);
    delete metadataObj;
}

void writeBackupAllMetadata(const std::string &batchDatetime, const std::string &tag, int backup_health) {
    writeBackupAllMetadata(BackupSetList::get_backupSet_path_prefix(SAVEMII), batchDatetime, tag, backup_health);
}

void writeBackupAllMetadata(const std::string &backupSet_path_prefix, const std::string &batchDatetime, const std::string &tag, int backup_health) {
    if (FSUtils::checkEntry(getBatchBackupPathRoot(backupSet_path_prefix, batchDatetime).c_str()) != 2) // no title has been copied
        return;
    Metadata *metadataObj = new Metadata(backupSet_path_prefix, batchDatetime, "", AmbientConfig::thisConsoleSerialId, tag);
    metadataObj->setBackupHealth(backup_health);
    metadataObj->write();
    delete metadataObj;
}

/// @brief If the console is switched off before the end, the tag says that the backup set is incomplete
void markBackupSetInProgress(const std::string &backupSet_path_prefix, const std::string &batchDatetime) {
    if (FSUtils::checkEntry((getBatchBackupPathRoot(backupSet_path_prefix, batchDatetime) + "/savemiiMeta.json").c_str()) == 0)
        writeBackupAllMetadata(backupSet_path_prefix, batchDatetime, _("BACKUP IN PROGRESS"), BACKUPSET_CONTAIN_ERRORS);
}

/// @brief The folder with the meta.xml and the icon that the console copies to the save of a title: the one of its update, if there is one
static std::string getMetaTitlePath(const std::string &storage, bool isWiiUSysTitle, uint32_t highID, uint32_t lowID) {
    const std::string updatePath = StringUtils::stringFormat("%s/usr/title/0005000e/%08x/meta", storage.c_str(), lowID);
    if (highID == 0x00050000 && FSUtils::checkEntry((updatePath + "/meta.xml").c_str()) == 1 && FSUtils::checkEntry((updatePath + "/iconTex.tga").c_str()) == 1)
        return updatePath;
    return StringUtils::stringFormat("%s/%s/title/%08x/%08x/meta", storage.c_str(), isWiiUSysTitle ? "sys" : "usr", highID, lowID);
}

/// @brief "Not Init" only means that meta.xml or title.tmd is missing. The title can have savedata anyway
/// @param title
/// @return
bool hasSavedataToBackup(Title *title) {
    return title->saveInit || hasSavedata(title, false, 0, "");
}

int countTitlesToSave(Title *titles, int count, bool onlySelectedTitles /*= false*/) {
    int titlesToSave = 0;
    for (int i = 0; i < count; i++) {
        if (titles[i].highID == 0 || titles[i].lowID == 0 || !hasSavedataToBackup(&titles[i]) || (titles[i].is_Inject && titles[i].vWiiHighID == 0)) {
            continue;
        }
        if (onlySelectedTitles)
            if (!titles[i].currentDataSource.selectedForBackup)
                continue;
        titlesToSave++;
    }
    return titlesToSave;
}


int backupAllSave(Title *titles, int count, const std::string &batchDatetime, int &titlesOK, bool onlySelectedTitles, eBackupLayout backup_layout) {
    if (savemng::firstSDWrite)
        sdWriteDisclaimer();

    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::immediateAbort = false;
    int titlesKO = 0;
    titlesOK = 0;

    InProgress::jobType = BACKUP;

    bool stat_manager_flag = (backup_layout == SAVEMII ? ENABLE_STAT_MANAGER : DISABLE_STAT_MANAGER);
    std::set<std::string> exportedPaths;

    for (int sourceStorage = 0; sourceStorage < 2; sourceStorage++) {
        for (int i = 0; i < count; i++) {
            if (onlySelectedTitles)
                if (!titles[i].currentDataSource.selectedForBackup)
                    continue;
            if (!hasSavedataToBackup(&titles[i]) || titles[i].is_GameCube || (backup_layout == EMULATOR && (titles[i].is_Inject || !titles[i].saveInit))) { // in emulator layout, injects have saves in the vWii side
                titles[i].currentDataSource.batchBackupState = OK_NO_DATA;                                            // .. so the restore process will be tried, in case we have been called from batchRestore
                titles[i].currentDataSource.selectedForBackup = false;
                continue;
            }
            uint32_t highID = titles[i].noFwImg ? titles[i].vWiiHighID : titles[i].highID;
            uint32_t lowID = titles[i].noFwImg ? titles[i].vWiiLowID : titles[i].lowID;
            if (highID == 0 || lowID == 0)
                continue;
            bool isUSB = titles[i].noFwImg ? false : titles[i].isTitleOnUSB;
            bool isWii = titles[i].is_Wii || titles[i].noFwImg;
            if ((sourceStorage == 0 && !isUSB) || (sourceStorage == 1 && isUSB)) // backup first WiiU USB savedata to slot 0
                continue;
            InProgress::titleName.assign(titles[i].shortName);
            InProgress::currentStep++;
            int emptySlot = getEmptySlot(&titles[i], batchDatetime);
            if (emptySlot < 0) {
                titlesKO++;
                titles[i].currentDataSource.batchBackupState = KO;
                continue;
            }
            uint8_t slot = (uint8_t) emptySlot;
            const std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
            std::string srcPath{};
            std::string dstPath{};
            switch (backup_layout) {
                case EMULATOR:
                    // we copy all content under the title's save folder
                    srcPath = StringUtils::stringFormat("%s/%08x/%08x", path.c_str(), highID, lowID);
                    dstPath = StringUtils::stringFormat("%s/%s/%s/%08x/%08x", backupPath, BackupSetList::get_backupSet_path_prefix(backup_layout).c_str(), batchDatetime.c_str(), highID, lowID);
                    if (!exportedPaths.insert(dstPath).second) // for emulator, only the active savedata (<- USB, that goes first) is copied, also if it fails
                        continue;
                    break;
                default:
                    srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, isWii ? "data" : "user");
                    dstPath = getBatchBackupPath(&titles[i], slot, batchDatetime);
                    break;
            }
            const std::string metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta", path.c_str(), highID, lowID);

//#define MOCKALLBACKUP
#ifndef MOCKALLBACKUP
            InProgress::copyErrorsCounter = 0; // per-title, so copyDir's result reflects THIS title only
            InProgress::promptedErrorsCounter = 0;
            const std::string noSpace = SaveSpace::checkSD({{srcPath, dstPath}});
            if (FSUtils::createFolder(dstPath.c_str())) { // also if it does not fit: the slot of the other storage must not change
                markBackupSetInProgress(BackupSetList::get_backupSet_path_prefix(backup_layout), batchDatetime);
                StatManager::enable_flags_for_backup();
                if (noSpace.empty() && StatManager::open_stat_file_for_write(dstPath)) {
                    if (isWii)
                        StatManager::set_default_stat_cfg_for_vwii_savedata(&titles[i]);
                    else
                        StatManager::set_default_stat_cfg_for_wiiu_savedata(&titles[i]);
                    FAT32EscapeFileManager::active_fat32_escape_file_manager = std::make_unique<FAT32EscapeFileManager>(dstPath);
                    if (FAT32EscapeFileManager::active_fat32_escape_file_manager->open_for_write()) {
                        Escape::setPrefix(srcPath, dstPath);
                        if (FSUtils::copyDir(srcPath, dstPath, GENERATE_FAT32_TRANSLATION_FILE, stat_manager_flag)) {
                            if (!isWii && FSUtils::checkEntry((metaSavePath + "/saveinfo.xml").c_str()) == 1 && backup_layout == SAVEMII)
                                FSUtils::copyFile(metaSavePath + "/saveinfo.xml", dstPath + "/savemii_saveinfo.xml");
                            if (FAT32EscapeFileManager::active_fat32_escape_file_manager->close()) {
                                std::string fat32_rename_file_path = FAT32EscapeFileManager::active_fat32_escape_file_manager->get_fat32_rename_file_path();
                                FAT32EscapeFileManager::active_fat32_escape_file_manager.reset();
                                if (StatManager::close_stat_file_for_write()) {
                                    bool savedata_contains_escaped_files = false;
                                    if (backup_layout == EMULATOR) {
                                        int number_of_lines = 0;
                                        std::string line;
                                        std::ifstream fat32_file(fat32_rename_file_path);
                                        while (std::getline(fat32_file, line))
                                            if (++number_of_lines == 2) {
                                                savedata_contains_escaped_files = true;
                                                break;
                                            }
                                    }
                                    if (backup_layout == SAVEMII || (backup_layout == EMULATOR && !savedata_contains_escaped_files)) {
                                        titles[i].currentDataSource.batchBackupState = OK;
                                        titles[i].currentDataSource.selectedForBackup = false;
                                        titlesOK++;
                                        if (backup_layout == SAVEMII)
                                            writeMetadata(&titles[i], slot, isUSB, batchDatetime, "", BACKUP_OK, FILES);
                                        if (backup_layout == EMULATOR) {
                                            // wipe unneeded meta files
                                            std::string stat_file_path = StatManager::get_savemii_stat_info_file_path(dstPath);
                                            unlink(stat_file_path.c_str());
                                            unlink(fat32_rename_file_path.c_str());
                                        }
                                        if (InProgress::abortTask) {
                                            if (Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), _("Do you want to cancel batch backup?")))
                                                return titlesKO;
                                            else
                                                InProgress::abortTask = false;
                                        }
                                        continue;
                                    }
                                    Console::showMessage(ERROR_CONFIRM, _("%s\n\nIt cannot be exported: some file names\nare not allowed in the SD card."), titles[i].shortName);
                                }
                            } else {
                                FAT32EscapeFileManager::active_fat32_escape_file_manager.reset();
                                StatManager::close_stat_file_for_write();
                            }
                        } else {
                            FAT32EscapeFileManager::active_fat32_escape_file_manager->close();
                            FAT32EscapeFileManager::active_fat32_escape_file_manager.reset();
                            StatManager::close_stat_file_for_write();
                        }
                    } else {
                        StatManager::close_stat_file_for_write();
                    }
                }
            }
            // backup for this tile has failed
            titlesKO++;
            titles[i].currentDataSource.batchBackupState = KO;
            switch (backup_layout) {
                case SAVEMII:
                    writeMetadata(&titles[i], slot, isUSB, batchDatetime, _("UNUSABLE SLOT - BACKUP FAILED"), BACKUP_KO, FILES);
                    break;
                case EMULATOR:
                    if (FSUtils::removeDir(dstPath))
                        unlink(dstPath.c_str());
                    break;
                default:
                    break;
            }
            const std::string failedTitle = noSpace.empty() ? titles[i].shortName : titles[i].shortName + ("\n\n" + noSpace);
            std::string errorMessage = StringUtils::stringFormat(_("%s\n\nBackup failed.\nErrors so far: %d\nDo you want to continue?"), failedTitle.c_str(), titlesKO);
            if (!Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), errorMessage.c_str())) {
                InProgress::abortTask = true;
                return titlesKO;
            }
#else
            // ALL OK
            titles[i].currentDataSource.batchBackupState = OK;
            titles[i].currentDataSource.selectedForBackup = false;
            titlesOK++;
/*
            // SOME ERRORS
            if (i % 2 == 0) {
                titles[i].currentDataSource.batchBackupState = OK;
                titles[i].currentDataSource.selectedForBackup = false;
                titlesOK++;
            } else {
                titles[i].currentDataSource.batchBackupState = KO;
            }
            if (i > 10)
                break;
*/
#endif
        }
    }
    return titlesKO;
}

/// @brief Deletes the old backup, but not the files that savemii has just created in the slot
static bool emptySlot(const std::string &path, eBackupFormat new_format = FILES) {
    DIR *dir = opendir(path.c_str());
    if (dir == nullptr)
        return false;
    std::vector<std::string> oldEntries;
    struct dirent *data;
    while ((data = readdir(dir)) != nullptr) {
        const std::string name = data->d_name;
        const bool isNew = name == "savemiiMeta.json" ||
                           (new_format == DATA_BIN ? name == "data.bin"
                                                   : name == StatManager::savemii_stat_info_file || "/" + name == FAT32EscapeFileManager::fat32_rename_file);
        if (name != "." && name != ".." && !isNew)
            oldEntries.push_back(path + "/" + name);
    }
    closedir(dir);

    bool deleted = true;
    for (const std::string &entry : oldEntries)
        if (!FSUtils::removeEntry(entry))
            deleted = false;
    return deleted;
}

int backupSavedata(Title *title, uint8_t slot, int8_t source_user, bool common, eBackupFormat backup_format, eSlotType slot_type, eAccountSource accountSource /*= USE_WIIU_PROFILES*/, const std::string &tag /* = "" */) {
    // we assume that the caller has verified that source data (common / user / all ) already exists
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::immediateAbort = false;
    if (!isSlotEmpty(title, slot, slot_type) &&
        !Console::promptConfirm(ST_WARNING, _("Backup found on this slot. Overwrite it?"))) {
        return -1;
    }
    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = BACKUP;
    uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;
    bool isUSB = title->noFwImg ? false : title->isTitleOnUSB;
    bool isWii = title->is_Wii || title->noFwImg;
    const std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
    std::string srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, isWii ? "data" : "user");
    const std::string baseDstPath = getBackupPath(title, slot, slot_type);
    std::string dstPath(baseDstPath);
    std::string srcCommonPath = srcPath + "/common";
    std::string dstCommonPath = dstPath + "/common";
    const std::string metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta", path.c_str(), highID, lowID);
    bool doBase = false;
    bool doCommon = false;
    std::vector<std::string> replacedSubpaths{}; // empty: the whole slot
    std::string errorMessage{};

    if (savemng::firstSDWrite)
        sdWriteDisclaimer();

    // code to check if data exist must be done before this point.

    if (!fits(title, SaveSpace::checkBackup(title, slot, source_user, common, backup_format, slot_type, accountSource)))
        return SaveSpace::NO_SPACE;

    if (!FSUtils::createFolder(dstPath.c_str())) {
        Console::showMessage(ERROR_SHOW, _("%s\nBackup failed. DO NOT restore from this slot."), title->shortName);
        return 8;
    }

    if (isWii && backup_format == FILES) {
        const std::string oldDataBin = dstPath + "/data.bin";
        if (FSUtils::checkEntry(oldDataBin.c_str()) == 1 && unlink(oldDataBin.c_str()) != 0) {
            Console::showMessage(ERROR_CONFIRM, _("Failed to delete file\n\n%s\n\n%s"), oldDataBin.c_str(), strerror(errno));
            return 8;
        }
    }

    if (slot_type == SAVEMII_SLOT)
        writeMetadata(title, slot, isUSB, _("BACKUP IN PROGRESS"), errorCode, backup_format);

    if (backup_format == DATA_BIN) {
        const std::string dataBin = dstPath + "/data.bin";
        const bool keepOldDataBin = slot_type == PRIVATE_SLOT;
        const std::string newDataBin = keepOldDataBin ? dataBin + ".tmp" : dataBin;
        uint64_t title_id = ((uint64_t) highID << 32) | lowID;
        char *error_message = nullptr;
        if (DataBin::pack(srcPath.c_str(), newDataBin.c_str(), title_id, NULL, error_message) != DBIN_OK) {
            errorMessage.assign(error_message);
            errorCode = 1024;
            unlink(newDataBin.c_str());
        } else if (keepOldDataBin) {
            unlink(dataBin.c_str());
            if (rename(newDataBin.c_str(), dataBin.c_str()) != 0) {
                errorMessage = StringUtils::stringFormat(_("Error renaming file \n%s\n\n%s"), newDataBin.c_str(), strerror(errno));
                errorCode = 1024;
            }
        } else if (!emptySlot(dstPath, DATA_BIN)) {
            errorMessage = _("Error deleting the old files of the slot.");
            errorCode = 8;
        }
        goto update_metadata_and_return;
    }

    switch (source_user) {
        case -3: // not possible
            Console::showMessage(ERROR_SHOW, _("source_user=-3 is not allowed for this task"));
            if (FSUtils::removeDir(dstPath))
                unlink(dstPath.c_str());
            return -1;
            break;
        case -2: // no user
            doBase = false;
            doCommon = common;
            break;
        case -1: // allusers + vWii
            doBase = true;
            doCommon = false;
            break;
        default: // source_user = 0 .. n
            doBase = true;
            doCommon = common;
            if (accountSource == USE_WIIU_PROFILES) {
                srcPath.append(StringUtils::stringFormat("/%s", AccountUtils::getWiiUAccPID(source_user)));
                dstPath.append(StringUtils::stringFormat("/%s", AccountUtils::getWiiUAccPID(source_user)));
            } else {
                srcPath.append(StringUtils::stringFormat("/%s", AccountUtils::getVolAccPID(source_user)));
                dstPath.append(StringUtils::stringFormat("/%s", AccountUtils::getVolAccPID(source_user)));
            }
            replacedSubpaths.push_back(StringUtils::stringFormat("%08x/user", lowID) + dstPath.substr(baseDstPath.size()));
            break;
    }
    if (doCommon)
        replacedSubpaths.push_back(StringUtils::stringFormat("%08x/user/common", lowID));

    StatManager::enable_flags_for_backup();
    if (!StatManager::open_stat_file_for_write(title, slot, replacedSubpaths)) {
        if (title->is_WiiUSysTitle) {
            Console::showMessage(ERROR_CONFIRM, _("Backup will not preserve permissions. This is a system title and backup will only proceed when you resolve the issue."));
            return 64;
        } else {
            if (!Console::promptConfirm(ST_WARNING, _("Backup will not preserve permissions. It can work (legacy mode) but it is advised to solve the issue and retry.")))
                return -1;
        }
    }

    if (isWii)
        StatManager::set_default_stat_cfg_for_vwii_savedata(title);
    else
        StatManager::set_default_stat_cfg_for_wiiu_savedata(title);

    FAT32EscapeFileManager::active_fat32_escape_file_manager = std::make_unique<FAT32EscapeFileManager>(baseDstPath);
    if (!FAT32EscapeFileManager::active_fat32_escape_file_manager->open_for_write(replacedSubpaths)) {
        if (StatManager::stat_file_handle != nullptr)
            StatManager::close_stat_file_for_write();
        Console::showMessage(ERROR_SHOW, _("%s\nBackup failed. DO NOT restore from this slot."), title->shortName);
        return 16;
    }

    // without this, old and new files would be mixed in the slot
    if ((doCommon && !FSUtils::removeEntry(dstCommonPath)) || (doBase && !(source_user == -1 ? emptySlot(dstPath) : FSUtils::removeEntry(dstPath)))) {
        errorMessage.append("\n" + (std::string) _("Error deleting the old files of the slot."));
        errorCode = 8;
        goto backup_cleanup_and_return;
    }

    if (doCommon) {
        Escape::setPrefix(srcCommonPath, dstCommonPath);
        if (!FSUtils::copyDir(srcCommonPath, dstCommonPath, GENERATE_FAT32_TRANSLATION_FILE, ENABLE_STAT_MANAGER)) {
            errorMessage.append("\n" + (std::string) _("Error copying common savedata."));
            errorCode = 1;
            goto backup_cleanup_and_return;
        }
    }

    if (doBase) {
        Escape::setPrefix(srcPath, dstPath);
        if (!FSUtils::copyDir(srcPath, dstPath, GENERATE_FAT32_TRANSLATION_FILE, ENABLE_STAT_MANAGER)) {
            errorMessage.append("\n" + (std::string) ((source_user == -1) ? _("Error copying savedata.")
                                                                          : _("Error copying profile savedata.")));
            errorCode += 2;
            goto backup_cleanup_and_return;
        }
    }

    if (!isWii && FSUtils::checkEntry((metaSavePath + "/saveinfo.xml").c_str()) == 1) {
        if (!FSUtils::copyFile(metaSavePath + "/saveinfo.xml", baseDstPath + "/savemii_saveinfo.xml")) {
            errorMessage.append("\n" + (std::string) _("Warning - Error copying metadata saveinfo.xml. Not critical."));
            errorCode += 0;
        }
    }


backup_cleanup_and_return:

    if (!FAT32EscapeFileManager::active_fat32_escape_file_manager->close()) {
        errorMessage.append("\n" + (std::string) _("Error closing FAT32 chars translation file"));
        errorCode += 32;
    }
    FAT32EscapeFileManager::active_fat32_escape_file_manager.reset();

    if (StatManager::stat_file_handle != nullptr) {
        if (!StatManager::close_stat_file_for_write()) {
            if (title->is_WiiUSysTitle) {
                Console::showMessage(ERROR_CONFIRM, _("Backup will not preserve permissions. This is a system title and backup will only proceed when you resolve the issue."));
                errorCode += 64;
            } else {
                Console::showMessage(WARNING_CONFIRM, _("Backup will not preserve permissions. It can work (legacy mode) but it is advised to solve the issue and retry."));
                writeMetadata(title, slot, isUSB, _("WARNING - NO PERMS"), errorCode, backup_format);  // TODO!  Now is useless ... will be overwritten later
            }
        }
    }

update_metadata_and_return:
    if (errorCode == 0) {
        if (slot_type == SAVEMII_SLOT)
            writeMetadata(title, slot, isUSB, tag, errorCode, backup_format);
    } else {
        errorMessage = (std::string) _("%s\nBackup failed. DO NOT restore from this slot.") + "\n" + errorMessage;
        Console::showMessage(ERROR_CONFIRM, errorMessage.c_str(), title->shortName);
        if (slot_type == SAVEMII_SLOT)
            writeMetadata(title, slot, isUSB, _("UNUSABLE SLOT - BACKUP FAILED"), errorCode, backup_format);
    }
    return errorCode;
}

/// @brief Checks the whole data.bin and tells the user what is wrong. Nothing is written. Batch jobs must call it before wiping
/// @param title
/// @param slot
/// @param slot_type
/// @param interactive true: the user can restore a data.bin with a wrong signature
/// @return
bool canRestoreDataBin(Title *title, uint8_t slot, eSlotType slot_type, bool interactive) {
    if (!DataBin::shared_keys_initialized) {
        Console::showMessage(ERROR_CONFIRM, _("%s\n\nThe data.bin has not been restored: there are no shared keys to decrypt it. Savedata in the console has not been changed.\n\n%s"), title->shortName, DataBin::errors_initializing_keys.c_str());
        return false;
    }

    DrawUtils::beginDraw();
    DrawUtils::clear(COLOR_BLACK);
    Console::consolePrintPosAligned(8, 0, 1, _("Checking data.bin. Please wait."));
    DrawUtils::endDraw();

    const std::string dataBinPath = getBackupPath(title, slot, slot_type) + "/data.bin";
    bool validSignature = false;
    char *error_message = nullptr;
    if (DataBin::verify(dataBinPath.c_str(), &validSignature, error_message) != DBIN_OK) {
        Console::showMessage(ERROR_CONFIRM, _("%s\n\nThe data.bin has not been restored: it is damaged, or the keys are wrong. Savedata in the console has not been changed.\n\n%s"), title->shortName, error_message);
        return false;
    }

    if (validSignature)
        return true;

    if (interactive)
        return Console::promptConfirm(ST_WARNING, _("The signature of this data.bin is not valid. The file can be damaged, or it was changed with a tool that does not sign it.\n\nRestore it anyway?"));

    Console::showMessage(ERROR_CONFIRM, _("%s\n\nThe data.bin has not been restored: its signature is not valid and it can be damaged. Savedata in the console has not been changed.\n\nTo restore it anyway, use the Restore task of the title."), title->shortName);
    return false;
}

/// @brief After a copyDir with errors: false if it could not even start, or if the user chose to stop
static bool userWantsToContinue() {
    return InProgress::promptedErrorsCounter > 0 && !InProgress::abortCopy;
}

int restoreSavedata(Title *title, uint8_t slot, int8_t source_user, int8_t wiiu_user, bool common, eBackupFormat backup_format, eSlotType slot_type, bool interactive /*= true*/) {
    // we assume that the caller has verified that source data (common / user / all ) already exists
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::immediateAbort = false;
    // THIS NOW CANNOT HAPPEN CHECK IF THIS IS STILL NEEEDED!!!!
    /*
    if (isSlotEmpty(title->highID, title->lowID, slot)) {
        Console::showMessage(ERROR_SHOW, _("%s\nNo backup found on selected slot."),title->shortName);
        return -2;
    }
    */

    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = RESTORE;
    uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;
    bool isUSB = title->noFwImg ? false : title->isTitleOnUSB;
    bool isWii = title->is_Wii || title->noFwImg;
    const std::string baseSrcPath = getBackupPath(title, slot, slot_type);
    std::string srcPath(baseSrcPath);
    const std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
    std::string dstPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, isWii ? "data" : "user");
    std::string srcCommonPath = srcPath + "/common";
    std::string dstCommonPath = dstPath + "/common";
    const std::string metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta", path.c_str(), highID, lowID);
    std::string storage_vol{};

    bool doBase = false;
    bool doCommon = false;
    bool singleUser = false;

    std::string errorMessage{};

    if (!StatManager::stat_file_exists(title, slot)) {
        StatManager::use_legacy_stat_cfg = true;
    } else {
        if (isWii || !StatManager::stat_file_exists(title, slot)) {
            StatManager::set_default_stat_cfg_for_vwii_savedata(title);
            // For vWii we will use legacy perms (666, id=, group =, because chown does not always work for SLCCMPT)
            StatManager::use_legacy_stat_cfg = true;
        } else {
            StatManager::set_default_stat_cfg_for_wiiu_savedata(title);
            StatManager::use_legacy_stat_cfg = false;
        }
    }

    if (interactive) {
        if (!Console::promptConfirm(ST_WARNING, _("Are you sure?")))
            return -1;
        if (backup_format == DATA_BIN && !canRestoreDataBin(title, slot, slot_type, INTERACTIVE))
            return -1;
        if (!fits(title, SaveSpace::checkRestore(title, slot, source_user, wiiu_user, common, backup_format, slot_type, false)))
            return SaveSpace::NO_SPACE;
        if (!FSUtils::folderEmpty(dstPath.c_str())) {
            // individual backups always to ROOT backupSet and always allusers
            BackupSetList::currentBackupSetList->saveBackupSetSubPath();
            BackupSetList::currentBackupSetList->setBackupSetSubPathToRoot();
            int slotb = getEmptySlot(title);
            if (slotb < 0) {
                if (!Console::promptConfirm(ST_WARNING, _("There is no empty slot to back up the current savedata first.\n\nContinue without a backup?"))) {
                    BackupSetList::currentBackupSetList->restoreBackupSetSubPath();
                    return -1;
                }
            } else if (Console::promptConfirm(ST_YES_NO, _("Backup current savedata first to next empty slot?")))
                if (!(backupSavedata(title, slotb, -1, true, FILES, SAVEMII_SLOT, USE_SD_OR_STORAGE_PROFILES, _("pre-Restore backup")) == 0)) {
                    Console::showMessage(ERROR_SHOW, _("Backup Failed - Restore aborted !!"));
                    BackupSetList::currentBackupSetList->restoreBackupSetSubPath();
                    return -1;
                }

            BackupSetList::currentBackupSetList->restoreBackupSetSubPath();
        }
    }

    if (!FSUtils::createFolderUnlocked(dstPath)) {
        Console::showMessage(ERROR_SHOW, _("%s\nRestore failed."), title->shortName);
        errorCode = 16;
        return errorCode;
    }

    if (backup_format == DATA_BIN) {
        char *error_message = nullptr;

        srcPath = srcPath + "/data.bin";

        //Console::showMessage(OK_CONFIRM,"unpack src: %s\nsdst: %s\n",srcPath.c_str(), dstPath.c_str());
        if (DataBin::unpack(srcPath.c_str(), dstPath.c_str(), SET_PERMS_TO_666, error_message) != DBIN_OK) {
            errorMessage.assign(error_message);
            errorCode = 1024;
            if (DataBin::files_with_errors == 0) // it has stopped before the end
                goto flush_volume;
        }
        goto initialize_title;
    }

    switch (source_user) {
        case -3: // not posible
            Console::showMessage(ERROR_SHOW, _("source_user=-3 is not allowed for this task"));
            if (FSUtils::removeDir(dstPath))
                unlink(dstPath.c_str());
            return -1;
            break;
        case -2: // no user
            doBase = false;
            doCommon = common;
            break;
        case -1: // allusers && vWii
            doBase = true;
            doCommon = false;
            break;
        default: // wiiu_user = 0 .. n
            doBase = true;
            doCommon = common;
            singleUser = true;
            srcPath.append(StringUtils::stringFormat("/%s", AccountUtils::getVolAccPID(source_user)));
            dstPath.append(StringUtils::stringFormat("/%s", AccountUtils::getWiiUAccPID(wiiu_user)));
            break;
    }

    StatManager::enable_flags_for_restore();
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;

    if (doCommon) {
        FSAMakeQuota(FSUtils::handle, FSUtils::newlibtoFSA(dstCommonPath).c_str(), 0x666, title->commonSaveSize);
        if (!FSUtils::copyDir(srcCommonPath, dstCommonPath, NOFAT32_TRANSLATION, ENABLE_STAT_MANAGER)) {
            errorMessage.append("\n" + (std::string) _("Error restoring common savedata."));
            errorCode = 1;
            if (!userWantsToContinue())
                goto flush_volume;
            InProgress::copyErrorsCounter = 0; // judge the base copy independently of a preceding common-copy error
            InProgress::promptedErrorsCounter = 0;
        }
    }

    if (doBase) {
        if (singleUser) {
            FSAMakeQuota(FSUtils::handle, FSUtils::newlibtoFSA(dstPath).c_str(), 0x666, title->accountSaveSize);
        } else {
            FSUtils::FSAMakeQuotaFromDir(srcPath.c_str(), dstPath.c_str(), title->accountSaveSize, title->commonSaveSize);
        }
        if (!FSUtils::copyDir(srcPath, dstPath, NOFAT32_TRANSLATION, ENABLE_STAT_MANAGER)) {
            errorMessage = errorMessage.append("\n" + (std::string) ((wiiu_user == -1) ? _("Error restoring savedata.")
                                                                                       : _("Error restoring profile savedata.")));
            errorCode += 2;
            if (!userWantsToContinue())
                goto flush_volume;
        }
    }

    storage_vol = (isWii ? "storage_slcc01:" : (isUSB ? FSUtils::getUSB() : "storage_mlc01:"));
    StatManager::device = storage_vol;

    // Both StatManager and FAT32EscapeFileManager will use these flags.
    StatManager::common_subpath = (singleUser && doCommon) ? StringUtils::stringFormat("%08x/user/common", lowID) : "";
    FAT32EscapeFileManager::common_subpath = StatManager::common_subpath;
    switch (source_user) {
        case -2:
            StatManager::source_profile_subpath = StringUtils::stringFormat("%08x/user/common", lowID);
            StatManager::enable_filtered_stat = true;
            StatManager::needs_profile_translation = false;
            FAT32EscapeFileManager::source_profile_subpath = StringUtils::stringFormat("%08x/user/common", lowID);
            FAT32EscapeFileManager::enable_filtered_escape_path = true;
            FAT32EscapeFileManager::needs_profile_translation = false;
            break;
        case -1:
            StatManager::enable_filtered_stat = false;
            FAT32EscapeFileManager::enable_filtered_escape_path = false;
            break;
        default:
            StatManager::enable_filtered_stat = true;
            StatManager::source_profile_subpath = StringUtils::stringFormat("%08x/user/%s", lowID, AccountUtils::getVolAccPID(source_user));
            StatManager::target_profile_subpath = StringUtils::stringFormat("%08x/user/%s", lowID, AccountUtils::getWiiUAccPID(wiiu_user));
            FAT32EscapeFileManager::enable_filtered_escape_path = true;
            FAT32EscapeFileManager::source_profile_subpath = StringUtils::stringFormat("%08x/user/%s", lowID, AccountUtils::getVolAccPID(source_user));
            FAT32EscapeFileManager::target_profile_subpath = StringUtils::stringFormat("%08x/user/%s", lowID, AccountUtils::getWiiUAccPID(wiiu_user));
            if (StatManager::source_profile_subpath != StatManager::target_profile_subpath) {
                StatManager::needs_profile_translation = true;
                FAT32EscapeFileManager::needs_profile_translation = true;
            } else {
                StatManager::needs_profile_translation = false;
                FAT32EscapeFileManager::needs_profile_translation = false;
            }
            break;
    }

    FAT32EscapeFileManager::allowed_escape_root = StringUtils::stringFormat("%s/%08x/%08x/", path.c_str(), highID, lowID);
    FAT32EscapeFileManager::rename_fat32_escaped_files(baseSrcPath, storage_vol, errorMessage, errorCode);

    if (!StatManager::use_legacy_stat_cfg) {
        bool permissionsAreSet = StatManager::open_stat_file_for_read(title, slot);
        if (permissionsAreSet) {
            permissionsAreSet = StatManager::apply_stat_file();
            if (!StatManager::close_stat_file_for_read())
                permissionsAreSet = false;
        }
        if (!permissionsAreSet || StatManager::files_with_666 > 0) {
            errorCode += 64;
            errorMessage.append(StatManager::get_error_message());
            if (InProgress::abortCopy)
                goto flush_volume;
        }
    }

initialize_title:

    if (!title->saveInit && title->is_Inject) {
        initializeVWiiInjectTitle(title, errorMessage, errorCode);
        goto flush_volume;
    }

    if (!title->saveInit && !isWii) {
        if (initializeWiiUTitle(title, errorMessage, errorCode))
            goto restoreSaveinfo;
        else
            goto flush_volume;
    }

restoreSaveinfo:
    if (!isWii)
        updateSaveinfo(title, source_user, wiiu_user, RESTORE, slot, title, errorMessage, errorCode);

flush_volume:
    FSUtils::flushVol(dstPath);

    if (errorCode != 0) {
        errorMessage = StringUtils::stringFormat(_("%s\nRestore failed."), title->shortName) + "\n" + errorMessage;
        Console::showMessage(ERROR_CONFIRM, "%s", errorMessage.c_str());
    }

    return errorCode;
}


/// @brief The folder of a vWii title also has its program, if it is installed as a channel
/// @param title
/// @return true if the folder of the title has nothing but savedata and metadata
bool canWipeMetadata(const Title *title) {
    if (!title->is_Wii && !title->noFwImg)
        return true;
    const std::string contentPath = StringUtils::stringFormat("storage_slcc01:/title/%08x/%08x/content", title->noFwImg ? title->vWiiHighID : title->highID, title->noFwImg ? title->vWiiLowID : title->lowID);
    DIR *dir = opendir(contentPath.c_str());
    if (dir == nullptr)
        return FSUtils::checkEntry(contentPath.c_str()) == 0;
    bool onlyMetadata = true;
    struct dirent *data;
    while (onlyMetadata && (data = readdir(dir)) != nullptr) {
        const std::string name = data->d_name;
        onlyMetadata = name == "." || name == ".." || name == "title.tmd";
    }
    closedir(dir);
    return onlyMetadata;
}

int wipeSavedata(Title *title, int8_t source_user, bool common, bool interactive /*= true*/, eAccountSource accountSource /*= USE_WIIU_PROFILES*/) {
    // we assume that the caller has verified that source data (common / user / all ) already exists
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::immediateAbort = false;
    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = WIPE_PROFILE;
    uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;
    bool isUSB = title->noFwImg ? false : title->isTitleOnUSB;
    bool isWii = title->is_Wii || title->noFwImg;
    std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save") : "storage_mlc01:/usr/save"));
    std::string titleSavePath = StringUtils::stringFormat("%s/%08x/%08x", path.c_str(), highID, lowID);
    std::string srcPath = StringUtils::stringFormat("%s/%s", titleSavePath.c_str(), isWii ? "data" : "user");
    std::string commonPath = srcPath + "/common";

    // THIS NOW CANNOT HAPPEN -  CHECK FROM WHERE CAN BE CALLED
    /*
    if (FSUtils::folderEmpty(srcPath.c_str())) {
        Console::showMessage(ERROR_SHOW, _("There is no Savedata to wipe!"));
        return 0;
    }
    */

    if (interactive) {
        if (source_user == -3) {
            if (!Console::promptConfirm(ST_WARNING, _("This option is a last resort in case something has gone wrong when\nrestoring data. It will wipe metadata and savedata, and the title \nwill become uninitialized. It does nothing to the installed game code.\nIt's equivalent to a complete savedata wipe from \nthe Wii U Data Management menu.\n\nContinue?")) || !Console::promptConfirm(ST_WIPE, _("Hm, are you REALLY sure?")))
                return -1;
        } else {
            if (!Console::promptConfirm(ST_WARNING, _("Are you sure?")) || !Console::promptConfirm(ST_WIPE, _("Hm, are you REALLY sure?")))
                return -1;
        }
        int slotb = getEmptySlot(title);
        // backup is always of full type
        if (slotb < 0) {
            if (!Console::promptConfirm(ST_WARNING, _("There is no empty slot to back up the current savedata first.\n\nContinue without a backup?")))
                return -1;
        } else if (Console::promptConfirm(ST_YES_NO, _("Backup current savedata first?")))
            if (!(backupSavedata(title, slotb, -1, true, FILES, SAVEMII_SLOT, accountSource, _("pre-Wipe backup")) == 0)) {
                Console::showMessage(ERROR_SHOW, _("Backup Failed - Wipe aborted !!"));
                return -1;
            };
    }

    bool doBase = false;
    bool doCommon = false;
    bool doMeta = false;

    switch (source_user) {
        case -3: // wipe meta+savedata
            doBase = false;
            doMeta = true;
            doCommon = false;
            break;
        case -2: // no user
            doBase = false;
            doCommon = common;
            doMeta = false;
            break;
        case -1: // allusers + vWii
            doBase = true;
            doCommon = false;
            doMeta = false;
            break;
        default: // source_user = 0 .. n
            doBase = true;
            doCommon = common;
            doMeta = false;
            if (accountSource == USE_WIIU_PROFILES)
                srcPath += "/" + std::string(AccountUtils::getWiiUAccPID(source_user));
            else
                srcPath += "/" + std::string(AccountUtils::getVolAccPID(source_user));
            break;
    }

    std::string errorMessage{};
    if (doCommon) {
        if (!FSUtils::removeDir(commonPath)) {
            errorMessage.append("\n" + (std::string) _("Error wiping common savedata."));
            errorCode = 1;
        }
        if (unlink(commonPath.c_str()) == -1) {
            errorMessage.append("\n" + (std::string) _("Error deleting common folder."));
            Console::showMessage(ERROR_CONFIRM, _("%s \n Failed to delete common folder:\n%s\n%s"), title->shortName, commonPath.c_str(), strerror(errno));
            errorCode += 2;
        }
    }

    if (doBase) {
        if (!FSUtils::removeDir(srcPath)) {
            errorMessage.append("\n" + (std::string) ((source_user == -1) ? _("Error wiping savedata.")
                                                                          : _("Error wiping profile savedata.")));
            errorCode += 4;
        }
        if ((source_user > -1) && !isWii) {
            if (unlink(srcPath.c_str()) == -1) {
                errorMessage.append("\n" + (std::string) ((source_user == -1) ? _("Error deleting savedata folder.")
                                                                              : _("Error deleting profile savedata folder.")));
                Console::showMessage(ERROR_CONFIRM, _("%s \n Failed to delete user folder:\n%s\n%s"), title->shortName, srcPath.c_str(), strerror(errno));
                errorCode += 8;
            }
        }
    }

    if (doMeta) {
        //Console::showMessage(ERROR_CONFIRM,"source_user: %d\ncommon: %s\ncommonPath: %s\nsrcPath: %s\n titleSavePath: %s\n",source_user,common ? "true":"false",commonPath.c_str(),srcPath.c_str(),titleSavePath.c_str());
        //return 0;
        if (!FSUtils::removeDir(titleSavePath)) {
            errorMessage.append("\n" + (std::string) _("Error wiping metadata+savedata."));
            errorCode += 16;
            goto flush;
        }
        if (unlink(titleSavePath.c_str()) == -1) {
            errorMessage.append("\n" + (std::string) _("Error deleting title folder."));
            Console::showMessage(ERROR_CONFIRM, _("%s \n Failed to delete title folder:\n%s\n%s"), title->shortName, titleSavePath.c_str(), strerror(errno));
            errorCode += 32;
            goto flush;
        }
        title->saveInit = false;
    }

flush:
    FSUtils::flushVol(srcPath);

    if (errorCode != 0) {
        errorMessage = (std::string) _("%s\nWipe failed.") + "\n" + errorMessage;
        Console::showMessage(ERROR_CONFIRM, errorMessage.c_str(), title->shortName);
    }
    return errorCode;
}

bool importFromLoadiine(Title *title, int8_t source_user, int8_t wiiu_user, bool common, int version, bool loadiine_mode) {
    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;
    char srcPath[PATH_SIZE];
    char dstPath[PATH_SIZE];
    if (!getLoadiineGameSaveDir(srcPath, title->productCode, title->shortName, title->highID, title->lowID))
        return false;
    if (version != 0)
        snprintf(srcPath + strlen(srcPath), PATH_SIZE - strlen(srcPath), "/v%i", version);
    if (!Console::promptConfirm(ST_WARNING, std::string(_("Are you sure?")) + "\n\n" + srcPath))
        return false;

    snprintf(dstPath, PATH_SIZE, "%s/usr/save/%08x/%08x/user", isUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:", highID, lowID);

    // the shared mode user is always in 'u', but it is listed as 'shared' if there are no other profiles
    const std::string srcUserPath = source_user > -1 ? std::string(srcPath) + "/" + (loadiine_mode == LOADIINE_SHARED_SAVEDATA ? "u" : AccountUtils::getVolAccPID(source_user)) : "";
    const std::string dstUserPath = source_user > -1 ? std::string(dstPath) + "/" + AccountUtils::getWiiUAccPID(wiiu_user) : "";
    const std::string srcCommonPath = std::string(srcPath) + (loadiine_mode == LOADIINE_SHARED_SAVEDATA ? "/c" : "/common");
    const std::string dstCommonPath = std::string(dstPath) + "/common";

    std::vector<SaveSpace::Copy> copies;
    if (source_user > -1)
        copies.push_back({srcUserPath, dstUserPath});
    if (common)
        copies.push_back({srcCommonPath, dstCommonPath});
    if (!fits(title, SaveSpace::checkConsole(title, copies, false)))
        return false;

    if (!FSUtils::folderEmpty(dstPath)) {
        int slotb = getEmptySlot(title);
        // backup is always of allusers
        if (slotb < 0) {
            if (!Console::promptConfirm(ST_WARNING, _("There is no empty slot to back up the current savedata first.\n\nContinue without a backup?")))
                return false;
        } else if (Console::promptConfirm(ST_YES_NO, _("Backup current savedata first?"))) {
            if (backupSavedata(title, slotb, -1, true, FILES, SAVEMII_SLOT, USE_SD_OR_STORAGE_PROFILES) != 0) {
                Console::showMessage(ERROR_SHOW, _("Backup Failed - Restore aborted !!"));
                return false;
            }
        }
    }

    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = importLoadiine;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;

    if (!FSUtils::createFolderUnlocked(dstPath)) {
        Console::showMessage(ERROR_SHOW, _("Failed to import savedata from loadiine."));
        return false;
    }

    StatManager::set_default_stat_cfg_for_wiiu_savedata(title);
    StatManager::use_legacy_stat_cfg = false;
    StatManager::enable_flags_for_restore();

    if (source_user > -1 && FSUtils::checkEntry(srcUserPath.c_str()) == 2) {
        FSAMakeQuota(FSUtils::handle, FSUtils::newlibtoFSA(dstUserPath).c_str(), 0x666, title->accountSaveSize);
        if (!FSUtils::copyDir(srcUserPath, dstUserPath, NOFAT32_TRANSLATION, ENABLE_STAT_MANAGER)) {
            Console::showMessage(ERROR_SHOW, _("Failed to import savedata from loadiine."));
            return false;
        }
    }
    if (common) {
        FSAMakeQuota(FSUtils::handle, FSUtils::newlibtoFSA(dstCommonPath).c_str(), 0x666, title->commonSaveSize);
        if (!FSUtils::copyDir(srcCommonPath, dstCommonPath, NOFAT32_TRANSLATION, ENABLE_STAT_MANAGER)) {
            Console::showMessage(ERROR_SHOW, _("Error restoring common savedata."));
            return false;
        }
    }

    if (!title->saveInit) {
        std::string errorMessage{};
        int errorCode = 0;
        if (!initializeWiiUTitle(title, errorMessage, errorCode)) {
            Console::showMessage(ERROR_CONFIRM, "%s\n%s", _("Failed to import savedata from loadiine."), errorMessage.c_str());
            return false;
        }
    }

    FSUtils::flushVol(dstPath);
    if (StatManager::files_with_666 > 0) {
        Console::showMessage(ERROR_CONFIRM, "%s\n%s", title->shortName, StatManager::get_error_message().c_str());
        return false;
    }
    return true;
}

bool exportToLoadiine(Title *title, int8_t source_user, int8_t wiiu_user, bool common, int version, bool loadiine_mode, eAccountSource accountSource /*=USE_SD_OR_STORAGE_PROFILES*/) {
    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = exportLoadiine;
    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;
    char srcPath[PATH_SIZE];
    char dstPath[PATH_SIZE];
    if (!getLoadiineGameSaveDir(dstPath, title->productCode, title->shortName, title->highID, title->lowID))
        return false;
    if (version != 0)
        snprintf(dstPath + strlen(dstPath), PATH_SIZE - strlen(dstPath), "/v%u", version);

    const std::string dstUserPath = source_user > -1 ? std::string(dstPath) + "/" + AccountUtils::getVolAccPID(wiiu_user) : "";
    const std::string dstCommonPath = common ? std::string(dstPath) + (loadiine_mode == LOADIINE_SHARED_SAVEDATA ? "/c" : "/common") : "";
    std::string question = std::string(_("Are you sure?")) + "\n\n" + dstPath;
    if ((!dstUserPath.empty() && !FSUtils::folderEmpty(dstUserPath.c_str())) || (!dstCommonPath.empty() && !FSUtils::folderEmpty(dstCommonPath.c_str())))
        question.append("\n\n").append(_("Loadiine already has this savedata here. It will be replaced."));
    if (!Console::promptConfirm(ST_WARNING, question))
        return false;

    if (savemng::firstSDWrite)
        sdWriteDisclaimer();

    snprintf(srcPath, PATH_SIZE, "%s/usr/save/%08x/%08x/user", isUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:", highID, lowID);
    // USE_WIIU_PROFILES would need changes in TitleOptionsState, that assumes that source uses is from getVolAcc.
    const std::string srcUserPath = source_user < 0 ? "" : std::string(srcPath) + "/" + (accountSource == USE_SD_OR_STORAGE_PROFILES ? AccountUtils::getVolAccPID(source_user) : AccountUtils::getWiiUAccPID(source_user));
    const std::string srcCommonPath = std::string(srcPath) + "/common";

    std::vector<SaveSpace::Copy> copies;
    if (source_user > -1)
        copies.push_back({srcUserPath, dstUserPath});
    if (common)
        copies.push_back({srcCommonPath, dstCommonPath});
    if (!fits(title, SaveSpace::checkSD(copies)))
        return false;

    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;

    if (!FSUtils::createFolder(dstPath)) {
        Console::showMessage(ERROR_SHOW, _("Failed to export savedata to loadiine."));
        return false;
    }

    if (source_user > -1 && FSUtils::checkEntry(srcUserPath.c_str()) == 2) {
        if (!FSUtils::removeEntry(dstUserPath) || !FSUtils::copyDir(srcUserPath, dstUserPath)) {
            Console::showMessage(ERROR_SHOW, _("Failed to export savedata to loadiine."));
            return false;
        }
    }
    if (common) {
        if ((FSUtils::checkEntry(srcCommonPath.c_str()) == 2 && !FSUtils::removeEntry(dstCommonPath)) || !FSUtils::copyDir(srcCommonPath, dstCommonPath)) {
            Console::showMessage(ERROR_SHOW, _("Error copying common savedata."));
            return false;
        }
    }
    return true;
}

void deleteSlot(Title *title, uint8_t slot, eSlotType slot_type) {
    if (!Console::promptConfirm(ST_WARNING, _("Are you sure?")) || !Console::promptConfirm(ST_WIPE, _("Hm, are you REALLY sure?")))
        return;
    InProgress::titleName.assign(title->shortName);
    std::string path = getBackupPath(title, slot, slot_type);
    if (slot_type == SAVEMII_SLOT) { // being paranoic
        if (path.find(backupPath) == std::string::npos && path != getDynamicBackupBasePathSGMGX(title)) {
            Console::showMessage(ERROR_SHOW, _("Error setting path. Aborting."));
            return;
        }
    } else if (slot_type == PRIVATE_SLOT) {
        if (path.find("external01/private") == std::string::npos) {
            Console::showMessage(ERROR_SHOW, _("Error setting path. Aborting."));
            return;
        }
    }

    if (FSUtils::checkEntry(path.c_str()) == 2) {
        if (FSUtils::removeDir(path)) {
            if (unlink(path.c_str()) == -1)
                Console::showMessage(ERROR_SHOW, _("Failed to delete slot %u."), slot_type == SAVEMII_SLOT ? slot : 0);
        } else
            Console::showMessage(ERROR_SHOW, _("Failed to delete slot %u."), slot_type == SAVEMII_SLOT ? slot : 0);
    } else {
        Console::showMessage(ERROR_CONFIRM, _("Folder %s\ndoes not exist."), path.c_str());
    }
}

bool wipeBackupSet(const std::string &backupSetEntry, bool force, eBackupLayout backup_layout /* = SAVEMII*/) {
    InProgress::jobType = WIPE_BACKUPSET;
    if (!force)
        if (!Console::promptConfirm(ST_WARNING, _("Wipe BackupSet - Are you sure?")) || !Console::promptConfirm(ST_WIPE, _("Wipe BackupSet - Hm, are you REALLY sure?")))
            return false;
    std::string path{};
    path = StringUtils::stringFormat("%s/%s/%s", backupPath, BackupSetList::get_backupSet_path_prefix(backup_layout).c_str(), backupSetEntry.c_str());

    if (FSUtils::checkEntry(path.c_str()) == 2) {
        // Marked before anything is deleted, and its metadata is the last file deleted: a set that is only partly deleted must not look like a good one
        Metadata metadata(path);
        metadata.read();
        metadata.setTag(_("ERROR WIPING BACKUPSET"));
        metadata.setBackupHealth(BACKUPSET_WIPE_ERROR);
        metadata.write(false);
        if (!emptySlot(path) || !FSUtils::removeDir(path) || unlink(path.c_str()) == -1) {
            metadata.write(false);
            Console::showMessage(ERROR_SHOW, _("Failed to delete backupSet %s."), backupSetEntry.c_str());
            return false;
        }
    } else {
        Console::showMessage(ERROR_CONFIRM, _("Folder %s\ndoes not exist."), backupSetEntry.c_str());
    }
    return true;
}

void sdWriteDisclaimer(Color bg_color /*= COLOR_BLACK*/) {
    DrawUtils::beginDraw();
    DrawUtils::clear(bg_color);
    Console::consolePrintPosAligned(8, 0, 1, _("Please wait. First write to (some) SDs can take several seconds."));
    DrawUtils::endDraw();
    savemng::firstSDWrite = false;
}

void summarizeBackupCounters(Title *titles, int titlesCount, int &titlesOK, int &titlesAborted, int &titlesWarning, int &titlesKO, int &titlesSkipped, int &titlesNotInitialized, std::vector<std::string> &failedTitles) {
    for (int i = 0; i < titlesCount; i++) {
        if (titles[i].highID == 0 || titles[i].lowID == 0 || (titles[i].is_Inject && titles[i].vWiiHighID == 0)) // || !titles[i].saveInit)
            titlesNotInitialized++;
        std::string failedTitle;

        switch (titles[i].currentDataSource.batchBackupState) {
            case OK:
                titlesOK++;
                break;
            case WR:
                titlesWarning++;
                break;
            case KO:
                titlesKO++;
                failedTitle.assign(titles[i].shortName);
                failedTitles.push_back(failedTitle);
                break;
            case ABORTED:
                titlesAborted++;
                break;
            case OK_NO_DATA:
                titlesNotInitialized++;
                titlesSkipped++;
                break;
            default:
                titlesSkipped++;
                break;
        }
    }
}

void showBatchStatusCounters(int titlesOK, int titlesAborted, int titlesWarning, int titlesKO, int titlesSkipped, int titlesNotInitialized, std::vector<std::string> &failedTitles) {


    const char *summaryTemplate;
    if (titlesNotInitialized == 0)
        summaryTemplate = _("Task completed. Results:\n\n- OK: %d\n- Warning: %d\n- KO: %d\n- Aborted: %d\n- Skipped: %d\n");
    else
        summaryTemplate = _("Task completed. Results:\n\n- OK: %d\n- Warning: %d\n- KO: %d\n- Aborted: %d\n- Skipped: %d (including %d notInitialized)\n");

    std::string summaryWithTitles = StringUtils::stringFormat(summaryTemplate, titlesOK, titlesWarning, titlesKO, titlesAborted, titlesSkipped, titlesNotInitialized);

    Style summaryStyle = OK_CONFIRM;
    if (titlesWarning > 0 || titlesAborted > 0)
        summaryStyle = WARNING_CONFIRM;
    if (titlesKO > 0) {
        summaryStyle = ERROR_CONFIRM;
        summaryWithTitles.append(_("\nFailed Titles:"));
        titleListInColumns(summaryWithTitles, failedTitles);
    }

    Console::showMessage(summaryStyle, summaryWithTitles.c_str());

    DrawUtils::beginDraw();
    DrawUtils::clear(COLOR_BACKGROUND);
    DrawUtils::endDraw();
}

bool isTitleUsingIdBasedPath(Title *title) {

    std::string idBasedPath = StringUtils::stringFormat("%s%s%08x%08x", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), title->highID, title->lowID);
    if (FSUtils::checkEntry(idBasedPath.c_str()) == 2)
        return true;
    else
        return false;
}

bool isTitleUsingTitleNameBasedPath(Title *title) {

    std::string titleNameBasedPath = StringUtils::stringFormat("%s%s%s", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), title->titleNameBasedDirName);
    if (FSUtils::checkEntry(titleNameBasedPath.c_str()) == 2)
        return true;
    else
        return false;
}

/// @brief Whether the title-name based folder has free slots for all the ones of the id based one
static bool slotsFitInTitleNameBasedPath(Title *title, const std::string &idBasedPath) {
    DIR *dir = opendir(idBasedPath.c_str());
    if (dir == nullptr)
        return true; // mergeTitleFolders shows the error
    int slotsToMove = 0;
    while (struct dirent *data = readdir(dir)) {
        uint32_t slot = 0;
        if (str2uint(slot, data->d_name, 10) == SUCCESS && slot <= 255)
            slotsToMove++;
    }
    closedir(dir);
    for (int slot = 0; slot < 256 && slotsToMove > 0; slot++)
        if (isSlotEmptyInTitleNameBasedPath(title, slot))
            slotsToMove--;
    return slotsToMove == 0;
}

bool renameTitleFolder(Title *title) {

    if (savemng::firstSDWrite)
        sdWriteDisclaimer();

    std::string idBasedPath = StringUtils::stringFormat("%s%s%08x%08x", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), title->highID, title->lowID);
    std::string titleNameBasedPath = StringUtils::stringFormat("%s%s%s", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), title->titleNameBasedDirName);

    if (FSUtils::checkEntry(titleNameBasedPath.c_str()) == 2) {
        if (!slotsFitInTitleNameBasedPath(title, idBasedPath)) {
            Console::showMessage(ERROR_CONFIRM, _("The backups of folder '%08x%08x' do not fit in the free slots of\n'%s'\n\nNothing has been moved. Please delete some slots and try again.\n\nBackup/restore operations will still use old '%08x%08x' folder"), title->highID, title->lowID, title->titleNameBasedDirName, title->highID, title->lowID);
            return false;
        }
        if (!mergeTitleFolders(title)) {
            Console::showMessage(ERROR_CONFIRM, _("Unable to merge folder '%08x%08x' with existent folder\n'%s'\n\nSome backups may have been moved to this last folder. Please fix errors and try again, or manually move contents from one folder to the other.\n\nBackup/restore operations will still use old '%08x%08x' folder"), title->highID, title->lowID, title->titleNameBasedDirName, title->highID, title->lowID);
            return false;
        }
        return true;
    }

    if (!mkdirAndUnlink(titleNameBasedPath)) {
        Console::showMessage(ERROR_CONFIRM, _("Error creating/removing (test) target folder\n\n%s\n\n%s\n\nMove not tried!\n\nBackup/restore operations will still use old '%08x%08x' folder"), titleNameBasedPath.c_str(), strerror(errno), title->highID, title->lowID);
        return false;
    }

    if (rename(idBasedPath.c_str(), titleNameBasedPath.c_str()) != 0) {
        Console::showMessage(ERROR_CONFIRM, _("Unable to rename folder '%08x%08x' to\n'%s'\n\n%s\n\nPlease fix errors and try again, or manually move contents from one folder to the other.\n\nBackup/restore operations will still use old '%08x%08x' folder"), title->highID, title->lowID, title->titleNameBasedDirName, strerror(errno), title->highID, title->lowID);
        return false;
    }

    return true;
}


bool mkdirAndUnlink(const std::string &path) {

    if (savemng::firstSDWrite)
        sdWriteDisclaimer();

    if (mkdir(path.c_str(), 0666) != 0) {
        Console::showMessage(ERROR_CONFIRM, _("Error while creating folder:\n\n%s\n\n%s"), path.c_str(), strerror(errno));
        return false;
    }

    if (unlink(path.c_str()) == -1) {
        Console::showMessage(ERROR_CONFIRM, _("Failed to delete (test) folder \n\n%s\n\n%s"), path.c_str(), strerror(errno));
        return false;
    }

    return true;
}

bool renameAllTitlesFolder(Title *titles, int titlesCount) {
    int errorCounter = 0;
    int titlesToMigrate = 0;

    for (int i = 0; i < titlesCount; i++) {
        std::string idBasedPath = StringUtils::stringFormat("%s%s%08x%08x", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), titles[i].highID, titles[i].lowID);
        if (FSUtils::checkEntry(idBasedPath.c_str()) == 0)
            continue;
        titlesToMigrate++;
    }

    int step = 1;
    for (int i = 0; i < titlesCount; i++) {

        std::string idBasedPath = StringUtils::stringFormat("%s%s%08x%08x", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), titles[i].highID, titles[i].lowID);
        if (FSUtils::checkEntry(idBasedPath.c_str()) == 0)
            continue;

        DrawUtils::beginDraw();
        DrawUtils::clear(COLOR_BACKGROUND);

        DrawUtils::setFontColor(COLOR_INFO);
        Console::consolePrintPos(-2, 6, ">> %s", titles[i].shortName);
        Console::consolePrintPosAligned(6, 4, 2, "%d/%d", step, titlesToMigrate);
        DrawUtils::setFontColor(COLOR_TEXT);
        Console::consolePrintPos(-2, 8, _("Migrating from folder: %08x%08x"), titles[i].highID, titles[i].lowID);
        Console::consolePrintPosMultiline(-2, 11, _("To: %s"), titles[i].titleNameBasedDirName);
        DrawUtils::endDraw();

        if (!renameTitleFolder(&titles[i])) {
            errorCounter++;
            std::string errorMessage = StringUtils::stringFormat(_("Error renaming/moving '%08x%08x' to \n\n'%s'\n\nConversion errors so far: %d\n\nDo you want to continue?\n"), titles[i].highID, titles[i].lowID, titles[i].titleNameBasedDirName, errorCounter);
            if (!Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), errorMessage.c_str())) {
                return false;
            }
        }
        step++;
    }
    return (errorCounter == 0);
}

bool mergeTitleFolders(Title *title) {

    int mergeErrorsCounter = 0;
    bool showAbortPrompt = false;

    std::string idBasedPath = StringUtils::stringFormat("%s%s%08x%08x", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), title->highID, title->lowID);
    std::string titleNameBasedPath = StringUtils::stringFormat("%s%s%s", backupPath, BackupSetList::currentBackupSetList->getBackupSetSubPath().c_str(), title->titleNameBasedDirName);

    DIR *dir = opendir(idBasedPath.c_str());
    if (dir == nullptr) {
        Console::showMessage(ERROR_CONFIRM, _("Error opening folder\n\n%s\n\n%s"), idBasedPath.c_str(), strerror(errno));
        return false;
    }
    struct dirent *data;
    while ((errno = 0, (data = readdir(dir)) != nullptr)) {

        if (strcmp(data->d_name, "..") == 0 || strcmp(data->d_name, ".") == 0)
            continue;

        if (mergeErrorsCounter > 0 && showAbortPrompt) {
            std::string errorMessage = StringUtils::stringFormat(_("Errors so far in this (sub)task: %d\nDo you want to continue?"), mergeErrorsCounter);
            if (!Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), errorMessage.c_str())) {
                closedir(dir);
                return false;
            }
            showAbortPrompt = false;
        }


        std::string sourcePath = StringUtils::stringFormat("%s/%s", idBasedPath.c_str(), data->d_name);
        std::string targetPath;

        uint32_t sourceSlot = 0;
        STR2UINT_ERROR convertRC = str2uint(sourceSlot, data->d_name, 10);
        if ((data->d_type & DT_DIR) == 0 || convertRC != SUCCESS || sourceSlot > 255) { // higly improbable, is not a savemii slot, but try to move it "as is" anyway
            targetPath = StringUtils::stringFormat("%s/%s", titleNameBasedPath.c_str(), data->d_name);
            if (FSUtils::checkEntry(targetPath.c_str()) != 0) {
                mergeErrorsCounter++;
                Console::showMessage(ERROR_CONFIRM, _("Cannot move %s from '%08x%08x' to\n\n%s\n\nfile already exists in target folder."), data->d_name, title->highID, title->lowID, targetPath.c_str());
                showAbortPrompt = true;
                continue;
            }
        } else {
            targetPath = StringUtils::stringFormat("%s/%d", titleNameBasedPath.c_str(), getEmptySlotInTitleNameBasedPath(title));
            if (!mkdirAndUnlink(targetPath)) {
                mergeErrorsCounter++;
                Console::showMessage(ERROR_CONFIRM, _("Error creating/removing (test) target folder\n\n%s\n\n%s\n\nMove not tried!"), targetPath.c_str(), strerror(errno));
                showAbortPrompt = true;
                continue;
            }
        }

        if (rename(sourcePath.c_str(), targetPath.c_str()) != 0) {
            mergeErrorsCounter++;
            Console::showMessage(ERROR_CONFIRM, _("Cannot rename folder '%08x%08x/%s' to\n\n%s\n\n%s"), title->highID, title->lowID, data->d_name, targetPath.c_str(), strerror(errno));
            showAbortPrompt = true;
            continue;
        }
    }

    if (errno != 0) {
        mergeErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error while parsing folder content\n\n%s\n\n%s\n\nMigration may be incomplete"), idBasedPath.c_str(), strerror(errno));
        closedir(dir);
        return false;
    }

    if (closedir(dir) != 0) {
        mergeErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error while closing folder\n\n%s\n\n%s"), idBasedPath.c_str(), strerror(errno));
        return false;
    }

    if (!FSUtils::folderEmpty(idBasedPath.c_str())) {
        mergeErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error merging folders: after moving all slots, folder\n\n%s\n\nis still not empty and cannot be deleted."), idBasedPath.c_str());
        return false;
    }

    if (unlink(idBasedPath.c_str()) == -1) {
        mergeErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Failed to delete (legacy) folder\n\n%s\n\n%s"), idBasedPath.c_str(), strerror(errno));
        return false;
    }

    return (mergeErrorsCounter == 0);
}

STR2UINT_ERROR str2uint(uint32_t &i, char const *s, int base /*= 0*/) // from https://stackoverflow.com/questions/194465/how-to-parse-a-string-to-an-int-in-c
{
    char *end;
    unsigned long l;
    errno = 0;
    l = strtoul(s, &end, base);
    if ((errno == ERANGE && l == ULONG_MAX) || l > UINT_MAX) {
        return OVERFLOW;
    }
    if (*s == '\0' || *end != '\0') {
        return INCONVERTIBLE;
    }
    i = l;
    return SUCCESS;
}

bool checkIfAllProfilesInFolderExists(const std::string &srcPath) {
    DIR *dir = opendir(srcPath.c_str());
    if (dir != nullptr) {
        struct dirent *data;
        while ((data = readdir(dir)) != nullptr) {
            if (strcmp(data->d_name, ".") == 0 || strcmp(data->d_name, "..") == 0 || !(data->d_type & DT_DIR))
                continue;
            if (strlen(data->d_name) == 8 && data->d_type & DT_DIR) {
                uint32_t pID;
                if (str2uint(pID, data->d_name, 16) != SUCCESS)
                    continue;
                if (!checkIfProfileExistsInWiiUAccounts(data->d_name)) {
                    Console::showMessage(ERROR_CONFIRM, _("Backup contains savedata for the profile '%s',\nbut the profile does not exists in this console"), data->d_name);
                    closedir(dir);
                    return false;
                }
            }
        }
    }
    closedir(dir);
    return true;
}

bool checkIfProfilesInTitleBackupExist(Title *title, uint8_t slot) {
    std::string srcPath;
    srcPath = getDynamicBackupPath(title, slot);

    return checkIfAllProfilesInFolderExists(srcPath);
}

void titleListInColumns(std::string &summaryWithTitles, const std::vector<std::string> &failedTitles) {
    int ctlLine = 0;
    for (const std::string &failedTitle : failedTitles) {
        summaryWithTitles.append("  " + failedTitle.substr(0, 30) + "      ");
        // if in the future we add a function to check backupSet status
        /*
            if (ctlLine > 7 ) {
                int notShown = failedTitles.size()-ctlLine-1;
                const char* moreTitlesTemp;
                if (notShown == 1)
                    moreTitlesTemp = _("\n...and %d more title, check the BackupSet content");
                else
                    moreTitlesTemp = _("\n...and %d more titles, check the BackupSet content");
                char moreTitles[80];
                snprintf(moreTitles,80,moreTitlesTemp,notShown);
                summaryWithTitles.append(moreTitles);
                break;
            }
            */
        if (ctlLine > 8) {
            int notShown = failedTitles.size() - ctlLine - 1;
            summaryWithTitles.append(StringUtils::stringFormat(_("... and %d more"), notShown));
            break;
        }
        if (++ctlLine % 2 == 0)
            summaryWithTitles.append("\n");
    }
}

bool getProfilesInPath(std::vector<std::string> &source_persistentIDs, const fs::path &source_path) {

    try {
        for (auto const &dir_entry : fs::directory_iterator{source_path}) {
            if (fs::is_directory(dir_entry.path())) {
                std::string dir_name = dir_entry.path().filename().string();
                std::transform(dir_name.begin(), dir_name.end(), dir_name.begin(), ::tolower);
                if (dir_name.compare("common") == 0)
                    dir_name = "00000000";
                source_persistentIDs.push_back("\"" + dir_name + "\"");
            }
        }
    } catch (fs::filesystem_error const &ex) {
        Console::showMessage(ERROR_CONFIRM, _("Error while reading folder content\n\n%s\n\n%s"), source_path.c_str(), ex.what());
        return false;
    }
    return true;
}

bool updateSaveinfoFile(const std::string &source_saveinfo_file, const std::string &target_saveinfo_file, std::vector<std::string> &source_persistentIDs, std::string &target_persistentID, bool is_all_users) {

    if (!is_all_users && source_persistentIDs.size() > 1)
        return false;

    std::vector<std::string> source_saveinfo;
    std::vector<std::string> target_saveinfo;

    std::string source_timestamp_middle;
    std::string source_timestamp_end;

    std::ifstream ifsSaveinfo(source_saveinfo_file);
    if (ifsSaveinfo.is_open()) {
        std::string line;
        while (std::getline(ifsSaveinfo, line))
            source_saveinfo.push_back(line);
        ifsSaveinfo.close();
    } else {
        Console::showMessage(ERROR_CONFIRM, _("Cannot open file for read\n\n%s\n\n%s"), source_saveinfo_file.c_str(), strerror(errno));
        return false;
    }

    bool source_persistentID_found = false;
    for (auto &source_persistentID : source_persistentIDs) {
        target_persistentID = is_all_users ? source_persistentID : target_persistentID;
        source_persistentID_found = false;
        for (auto &lineString : source_saveinfo) { // look for source_persistentID in source saveinfo
            size_t ind = lineString.find(source_persistentID);
            if (ind != std::string::npos) { // found persistentID
                std::string source_timestamp = lineString;
                source_timestamp.replace(ind, 10, target_persistentID);
                ind = source_timestamp.find("</info>");
                if (ind == std::string::npos) { // info not found
                    source_timestamp_middle = source_timestamp;
                    ind = source_timestamp.find("<account");
                    if (ind != std::string::npos) {
                        source_timestamp.replace(ind, 8, "</info>");
                        source_timestamp_end = source_timestamp;
                    } else {
                        break; // source is broken
                    }
                } else { // info found
                    source_timestamp_end = source_timestamp;
                    source_timestamp.replace(ind, 7, "<account");
                    source_timestamp_middle = source_timestamp;
                }
                source_persistentID_found = true;
                break;
            }
        }

        if (!source_persistentID_found)
            continue;

        if (target_saveinfo.size() == 0) { // read target saveinfo only once
            errno = 0;
            std::ifstream ifsDstSaveinfo(target_saveinfo_file);
            if (ifsDstSaveinfo.is_open()) {
                std::string line;
                while (std::getline(ifsDstSaveinfo, line))
                    target_saveinfo.push_back(line);
                if (target_saveinfo.size() == 0) {
                    target_saveinfo.push_back("<?xml version=\"1.0\" encoding=\"utf-8\"?><info><account");
                    target_saveinfo.push_back(source_timestamp_end);
                }
                ifsDstSaveinfo.close();
            } else {
                if (errno == 2) { // if it does not exists, just create vestor representation with the user being copied
                    target_saveinfo.push_back("<?xml version=\"1.0\" encoding=\"utf-8\"?><info><account");
                    target_saveinfo.push_back(source_timestamp_end);
                    continue;
                } else {
                    Console::showMessage(ERROR_CONFIRM, _("Cannot open file for read\n\n%s\n\n%s"), target_saveinfo_file.c_str(), strerror(errno));
                    return false;
                }
            }
        }

        size_t target_saveinfo_size = target_saveinfo.size(); // modifiy/add target user info in target saveinfo using source saveinfo
        for (size_t i = 0; i < target_saveinfo_size; i++) {
            std::string lineString = target_saveinfo.at(i);
            size_t ind_t_persistendID = lineString.find(target_persistentID);
            size_t ind_end_info = lineString.find("</info>");
            if (ind_t_persistendID == std::string::npos && ind_end_info == std::string::npos) {
                continue;
            } else if (ind_t_persistendID != std::string::npos && ind_end_info == std::string::npos) {
                target_saveinfo.at(i) = source_timestamp_middle;
                break;
            } else if (ind_t_persistendID != std::string::npos && ind_end_info != std::string::npos) {
                target_saveinfo.at(i) = source_timestamp_end;
                break;
            } else if (ind_t_persistendID == std::string::npos && ind_end_info != std::string::npos) {
                target_saveinfo.push_back(target_saveinfo.at(i));
                target_saveinfo.at(i) = source_timestamp_middle;
                break;
            }
        }
    }

    if (target_saveinfo.size() > 0) { // only write taget saveinfo if we have modified something

        std::ofstream ofsDstSaveinfo(target_saveinfo_file);
        if (!ofsDstSaveinfo.is_open()) {
            Console::showMessage(ERROR_CONFIRM, _("Cannot open file for write\n\n%s\n\n%s"), target_saveinfo_file.c_str(), strerror(errno));
            return false;
        }

        for (auto &line : target_saveinfo)
            ofsDstSaveinfo << line << std::endl;
        ofsDstSaveinfo.close();

        if (ofsDstSaveinfo.fail()) {
            Console::showMessage(ERROR_CONFIRM, _("Error closing file\n\n%s\n\n%s"), target_saveinfo_file.c_str(), strerror(errno));
        }
    }
    return true;
}


bool initializeWiiUTitle(Title *title, std::string &errorMessage, int &errorCode) {

    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;
    bool isWiiUSysTitle = title->is_WiiUSysTitle;
    const std::string path = isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save";


    const std::string metaTitlePath = getMetaTitlePath(isUSB ? FSUtils::getUSB() : "storage_mlc01:", isWiiUSysTitle, highID, lowID);
    const std::string metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta", path.c_str(), highID, lowID);
    const std::string titleSavePath = StringUtils::stringFormat("%s/%08x/%08x", path.c_str(), highID, lowID);
    const std::string userPath = StringUtils::stringFormat("%s/%08x/%08x/user", path.c_str(), highID, lowID);
    FSError fserror;

    if (FSAMakeQuota(FSUtils::handle, FSUtils::newlibtoFSA(metaSavePath).c_str(), 0x666, 0x80000) != FS_ERROR_OK && FSUtils::checkEntry(metaSavePath.c_str()) != 2) {
        errorMessage.append("\n" + StringUtils::stringFormat(_("Error setting quota for %s"), metaSavePath.c_str()));
        errorCode += 4;
        goto error;
    }

    // a title with a meta.xml is taken as initialized the next time savemii starts, even if the file is incomplete
    if (!FSUtils::copyFile(metaTitlePath + "/meta.xml", metaSavePath + "/meta.xml")) {
        unlink((metaSavePath + "/meta.xml").c_str());
        errorCode += 8;
        goto error;
    }

    if (!FSUtils::copyFile(metaTitlePath + "/iconTex.tga", metaSavePath + "/iconTex.tga")) {
        unlink((metaSavePath + "/iconTex.tga").c_str());
        unlink((metaSavePath + "/meta.xml").c_str());
        errorCode += 16;
        goto error;
    }

    if (FSUtils::setOwnerAndMode(metaOwnerId, metaGroupId, (FSMode) 0x600, titleSavePath, fserror))
        if (FSUtils::setOwnerAndMode(metaOwnerId, metaGroupId, (FSMode) 0x640, metaSavePath, fserror))
            if (FSUtils::setOwnerAndMode(metaOwnerId, metaGroupId, (FSMode) 0x640, metaSavePath + "/meta.xml", fserror))
                if (FSUtils::setOwnerAndMode(metaOwnerId, metaGroupId, (FSMode) 0x640, metaSavePath + "/iconTex.tga", fserror))
                    if (FSUtils::setOwnerAndMode(metaOwnerId, metaGroupId, (FSMode) 0x600, userPath, fserror)) {
                        title->saveInit = true;
                        return true; // goto restoreSaveinfo
                    }
    errorCode += 32;
    errorMessage.append("\n" + (std::string) FSAGetStatusStr(fserror));
    // something has gone wrong
error:
    errorMessage.append("\n" + (std::string) _("Error creating init data"));
    return false; // goto end
}

bool initializeVWiiInjectTitle(Title *title, std::string &errorMessage, int &errorCode) {

    //target tmd info
    uint32_t highID = title->vWiiHighID;
    uint32_t lowID = title->vWiiLowID;
    // for vWii injects, check is title.tmd exists. It seems to be created if it not exists when launching the game even if the savedata exists, but just in case ...
    std::string lowIDPath = StringUtils::stringFormat("storage_slcc01:/title/%08x/%08x", highID, lowID);
    std::string titleTmdFolder = StringUtils::stringFormat("%s/content", lowIDPath.c_str());
    std::string titleTmdPath = titleTmdFolder + "/title.tmd";

    if (!FSUtils::createFolderUnlocked(titleTmdFolder)) {
        errorCode += 64;
        goto errorVWii;
    }

    FSError fserror;
    if (FSUtils::checkEntry(titleTmdPath.c_str()) != 1) {
        //source tmd info
        uint32_t wiiUHighID = title->highID;
        uint32_t wiiULowID = title->lowID;
        bool wiiUisUSB = title->isTitleOnUSB;
        const std::string wiiUPath = (wiiUisUSB ? (FSUtils::getUSB() + "/usr/title").c_str() : "storage_mlc01:/usr/title");
        std::string sourceTitleTmdPath = StringUtils::stringFormat("%s/%08x/%08x/code/rvlt.tmd", wiiUPath.c_str(), wiiUHighID, wiiULowID);

        bool ownersOk = FSUtils::setOwnerAndMode(0, 0, (FSMode) 0x664, lowIDPath, fserror) && FSUtils::setOwnerAndMode(0, 0, (FSMode) 0x660, titleTmdFolder, fserror);

        // in vWii, a file only accepts another owner while it is empty ("non empty" error)
        if (FILE *titleTmd = fopen(titleTmdPath.c_str(), "wb"); titleTmd != nullptr) {
            fclose(titleTmd);
            ownersOk = ownersOk && FSUtils::setOwnerAndMode(0, 0, (FSMode) 0x660, titleTmdPath, fserror);
        }

        if (!FSUtils::copyFile(sourceTitleTmdPath, titleTmdPath)) {
            unlink(titleTmdPath.c_str()); // even an incomplete title.tmd would mark the title as initialized
            errorCode += 128;
            goto errorVWii;
        }

        if (ownersOk) {
            fserror = FSAChangeMode(FSUtils::handle, FSUtils::newlibtoFSA(titleTmdPath).c_str(), (FSMode) 0x660); // copyFile leaves 666
            if (fserror == FS_ERROR_OK) {
                title->saveInit = true;
                return true; // goto end
            }
        }
    } else
        return true;

    errorCode += 256;
    errorMessage.append("\n" + (std::string) FSAGetStatusStr(fserror));
    // something has gone wrong
errorVWii:
    errorMessage.append("\n" + (std::string) _("Error creating vWii init data"));
    return false; // we go to end anyway ...
}

bool updateSaveinfo(Title *title, int8_t source_user, int8_t wiiu_user, eJobType jobType, uint8_t slot, Title *source_title, std::string &errorMessage, int &errorCode) {

    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;
    const std::string basePath = isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save";
    const std::string metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta", basePath.c_str(), highID, lowID);

    std::string profilesPath{};
    std::string source_saveinfo_file{};

    switch (jobType) {
        case RESTORE:
            profilesPath = getDynamicBackupPath(title, slot);
            source_saveinfo_file = profilesPath + "/savemii_saveinfo.xml";
            break;
        case COPY_TO_OTHER_DEVICE:
        case PROFILE_TO_PROFILE:
        case MOVE_PROFILE: {
            bool source_isUSB = source_title->isTitleOnUSB;
            const std::string source_basePath = source_isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save";
            const std::string source_metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta", source_basePath.c_str(), highID, lowID);
            profilesPath = StringUtils::stringFormat("%s/%08x/%08x/user", source_basePath.c_str(), highID, lowID);
            source_saveinfo_file = source_metaSavePath + "/saveinfo.xml";
        } break;
        default:
            return false;
    }

    if (FSUtils::checkEntry(source_saveinfo_file.c_str()) != 1) {
        errorMessage.append("\n" + StringUtils::stringFormat(_("Sourcce saveinfo\n%s\n not found."), source_saveinfo_file.c_str()));
        return false;
    }

    std::string target_saveinfo_file = metaSavePath + "/saveinfo.xml";

    std::string target_persistentID{};
    std::vector<std::string> source_persistentIDs;

    switch (source_user) {
        case -3:
            break;
        case -2:
            source_persistentIDs.push_back("\"00000000\"");
            target_persistentID = "\"00000000\"";
            break;
        case -1:
            getProfilesInPath(source_persistentIDs, profilesPath);
            break;
        default:
            source_persistentIDs.push_back((std::string) "\"" + (AccountUtils::getVolAccPID(source_user)) + "\"");
            target_persistentID = (std::string) "\"" + AccountUtils::getWiiUAccPID(wiiu_user) + "\"";
            break;
    }

    FSError fserror;
    if (updateSaveinfoFile(source_saveinfo_file, target_saveinfo_file, source_persistentIDs, target_persistentID, source_user == -1)) {
        if (FSUtils::setOwnerAndMode(metaOwnerId, metaGroupId, (FSMode) 0x600, target_saveinfo_file, fserror)) {
            return true; // go to end
        } else {
            errorMessage.append("\n" + (std::string) FSAGetStatusStr(fserror));
        }
    }
    errorMessage.append("\n" + (std::string) _("Warning - Error copying metadata saveinfo.xml. Not critical.\n"));
    errorCode += 512;
    return false;
}

bool setOwnerAndModeForTitle(Title *title) {

    uint32_t owner;
    uint32_t group;
    FSMode mode = (FSMode) 0x660;

    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::immediateAbort = false;
    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = BACKUP;
    uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;
    bool isUSB = title->noFwImg ? false : title->isTitleOnUSB;
    bool isWii = title->is_Wii || title->noFwImg;
    const std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
    std::string srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, isWii ? "data" : "user");

    const std::string metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta", path.c_str(), highID, lowID);

    if (isWii) {
        owner = 0x1035;
        group = 0x3031;
    } else {
        owner = title->lowID;
        group = title->groupID;
    }
    //Console::showMessage(ERROR_CONFIRM, "%08x - %08x - %08x - %s", owner, group, mode, srcPath.c_str());

    FSError fserror;
    InProgress::copyErrorsCounter = 0; // setOwnerAndModeRec requires the counter zeroed on entry
    InProgress::promptedErrorsCounter = 0;
    FSUtils::setOwnerAndModeRec(owner, group, mode, srcPath, fserror);


    if (isWii)
        FSUtils::setOwnerAndMode(owner, group, (FSMode) 0x600, srcPath, fserror);
    else
        FSUtils::setOwnerAndMode(0x100000f6, 0x400, (FSMode) 0x600, srcPath, fserror);

    FSUtils::flushVol(srcPath);

    return true;
}


bool setLegacyOwnerAndModeForTitle(Title *title) {

    uint32_t owner = AmbientConfig::savemii_title_id;
    uint32_t group = 0x400;
    FSMode mode = (FSMode) 0x666;

    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::immediateAbort = false;
    InProgress::titleName.assign(title->shortName);
    InProgress::jobType = BACKUP;
    uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;
    bool isUSB = title->noFwImg ? false : title->isTitleOnUSB;
    bool isWii = title->is_Wii || title->noFwImg;
    const std::string path = (isWii ? "storage_slcc01:/title" : (isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
    std::string srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), highID, lowID, isWii ? "data" : "user");

    const std::string metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta", path.c_str(), highID, lowID);

    //Console::showMessage(ERROR_CONFIRM, "%08x - %08x - %08x - %s", owner, group, mode, srcPath.c_str());

    FSError fserror;
    InProgress::copyErrorsCounter = 0; // setOwnerAndModeRec requires the counter zeroed on entry
    InProgress::promptedErrorsCounter = 0;
    FSUtils::setOwnerAndModeRec(owner, group, mode, srcPath, fserror);

    FSUtils::flushVol(srcPath);

    return true;
}

/// @brief If a data.bin is found on the slot, check if it corresponds to the current title. For user created injects, title they can be different even if the savedata (with a wii titleid) belongs to the title (with a cooked title id).
/// @param title
/// @param slot_or_version
/// @param gameBackupBasePath
/// @return
bool check_data_bin_vs_title_id(Title *title, int slot_or_version, const std::string &gameBackupBasePath) {
    bool data_bin_vs_title_id_mismatch = true;
    std::string srcPath;
    if (gameBackupBasePath.find("external01/private") == std::string::npos)
        srcPath = getDynamicBackupPath(title, slot_or_version);
    else
        srcPath = gameBackupBasePath;
    uint64_t title_id = 0;
    char *error_message = nullptr;
    std::string data_bin_path = srcPath + "/data.bin";
    if (DataBin::get_title_id(data_bin_path.c_str(), &title_id, error_message) != DBIN_OK)
        Console::showMessage(ERROR_CONFIRM, "DBIN_ERR - %s\n", error_message);
    uint32_t data_bin_high_id = (uint32_t) (title_id >> 32);
    uint32_t data_bin_low_id = (uint32_t) (title_id & 0xffffffff);
    if ((data_bin_high_id == title->vWiiHighID) && (data_bin_low_id == title->vWiiLowID))
        data_bin_vs_title_id_mismatch = false;

    /*
    Console::showMessage(OK_CONFIRM, "path: %s\n%08x\n%08x\n%08x\n%08x\n%16llx\nMac: %02x:%02x:%02x:%02x:%02x:%02x\nid:%08x  key_id:%08x\nshared:%s  private:%s   mac:%s\npriv: %02x%02x%02x   sig: %02x%02x%02x\nmess:", data_bin_path.c_str(),
                         data_bin_high_id, title->vWiiHighID, data_bin_low_id, title->vWiiLowID, title_id,
                         DataBin::ng_mac[0], DataBin::ng_mac[1], DataBin::ng_mac[2], DataBin::ng_mac[3], DataBin::ng_mac[4], DataBin::ng_mac[5],
                         DataBin::ng_id, DataBin::ng_key_id,
                         DataBin::shared_keys_initialized ? "yes" : "no",
                         DataBin::private_keys_initialized ? "yes" : "no",
                         DataBin::mac_in_databin_initialized ? "yes" : "no",
                         DataBin::ng_priv[0],DataBin::ng_priv[1],DataBin::ng_priv[2],
                         DataBin::ng_sig[0],DataBin::ng_sig[1],DataBin::ng_sig[2],
                        DataBin::errors_initializing_keys.c_str());
    */


    return data_bin_vs_title_id_mismatch;
}