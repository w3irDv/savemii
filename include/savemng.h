#pragma once

#include <ApplicationState.h>
#include <filesystem>
#include <stdint.h>
#include <string>
#include <utils/Colors.h>
#include <utils/CustomTypes.h>
#include <utils/DrawUtils.h>
#include <utils/FSUtils.h>
#include <utils/InProgress.h>
#include <utils/TitleUtils.h>
#include <vector>

namespace fs = std::filesystem;

#define PATH_SIZE                0x400

#define ONLY_SELECTED_TITLES     true
#define ALL_TITLES               false
#define INTERACTIVE              true
#define NON_INTERACTIVE          false
#define INCLUDE_COMMON           true
#define SKIP_COMMON              false
#define LOADIINE_SHARED_SAVEDATA true
#define LOADIINE_UNIQUE_SAVEDATA false

#define BACKUPSET_CONTAIN_ERRORS (-1)
#define BACKUPSET_OK             0
#define BACKUPSET_WIPE_ERROR     (-2)

#define BACKUP_OK                0
#define BACKUP_KO                (-1)

namespace savemng {
    inline bool firstSDWrite = true;
};

struct titlesNEProfiles {
    int index;
    std::string nEProfiles;
};

enum eAccountSource {
    USE_WIIU_PROFILES,
    USE_SD_OR_STORAGE_PROFILES
};

enum eSlotType {
    SAVEMII_SLOT,
    PRIVATE_SLOT
};

bool hasProfileSave(Title *title, bool inSD, bool iine, const char *user, uint8_t slot, int version, bool loadiine_savedata_mode, const char *game_backup_base_path);
bool hasCommonSave(Title *title, bool inSD, bool iine, uint8_t slot, int version, bool loadiine_savedata_mode, const char *game_backup_base_path);
bool hasSavedata(Title *title, bool inSD, uint8_t slot, const char *game_backup_base_path);
bool hasSavedataToBackup(Title *title);
bool getLoadiineGameSaveDir(char *out, const char *productCode, const char *titleName, const uint32_t highID, const uint32_t lowID);
bool getLoadiineSaveVersionList(std::vector<unsigned int> &versionList, const char *gamePath);
bool isSlotEmpty(Title *title, uint8_t slot, eSlotType slot_type = SAVEMII_SLOT);
bool isSlotEmpty(Title *title, uint8_t slot, const std::string &batchDatetime);
std::string getNowDateForFolder() __attribute__((hot));
std::string getNowDate() __attribute__((hot));
void writeMetadata(Title *title, uint8_t slot, bool isUSB, const std::string &tag, int backup_health, eBackupFormat backup_format) __attribute__((hot));
void writeMetadata(Title *title, uint8_t slot, const std::string &source, const std::string &tag, int backup_health, eBackupFormat backup_format);
void writeMetadata(uint32_t highID, uint32_t lowID, const std::string title_name, const std::string path, const std::string &source, const std::string serialId, const std::string &batchDatetime, const std::string &tag, int backup_health, eBackupFormat backup_format);
void writeBackupAllMetadata(const std::string &Date, const std::string &tag, int backup_health);
void writeBackupAllMetadata(const std::string &backupSet_path_prefix, const std::string &Date, const std::string &tag, int backup_health);
void markBackupSetInProgress(const std::string &backupSet_path_prefix, const std::string &batchDatetime);
int backupAllSave(Title *titles, int count, const std::string &batchDatetime, int &titlesOK, bool onlySelectedTitles, eBackupLayout backup_layout = SAVEMII) __attribute__((hot));
int countTitlesToSave(Title *titles, int count, bool onlySelectedTitles = false) __attribute__((hot));
int backupSavedata(Title *title, uint8_t slot, int8_t source_user, bool common, eBackupFormat backup_format, eSlotType slot_type, eAccountSource accountSource = USE_WIIU_PROFILES, const std::string &tag = "") __attribute__((hot));
int restoreSavedata(Title *title, uint8_t slot, int8_t source_user, int8_t wiiu_user, bool common, eBackupFormat backup_format, eSlotType slot_type, bool interactive = true) __attribute__((hot));
bool canWipeMetadata(const Title *title);
int wipeSavedata(Title *title, int8_t source_user, bool common, bool interactive = true, eAccountSource accountSource = USE_WIIU_PROFILES) __attribute__((hot));
int copySavedataToOtherProfile(Title *title, int8_t source_user, int8_t wiiu_user, bool interactive = true, eAccountSource accountSource = USE_WIIU_PROFILES) __attribute__((hot));
int moveSavedataToOtherProfile(Title *title, int8_t source_user, int8_t wiiu_user, bool interactive = true, eAccountSource accountSource = USE_WIIU_PROFILES) __attribute__((hot));
int copySavedataToOtherDevice(Title *title, Title *titled, int8_t source_user, int8_t wiiu_user, bool common, bool interactive = true, eAccountSource accountSource = USE_WIIU_PROFILES) __attribute__((hot));
bool importFromLoadiine(Title *title, int8_t source_user, int8_t wiiu_user, bool common, int version, bool loadiine_mode);
bool exportToLoadiine(Title *title, int8_t source_user, int8_t wiiu_user, bool common, int version, bool loadiine_mode, eAccountSource accountSource = USE_SD_OR_STORAGE_PROFILES);
void deleteSlot(Title *title, uint8_t slot, eSlotType slot_stype);
bool wipeBackupSet(const std::string &backupSetEntry, bool force, eBackupLayout backup_layout = SAVEMII);
void sdWriteDisclaimer(Color = COLOR_BLACK);
void summarizeBackupCounters(Title *titles, int titlesCount, int &titlesOK, int &titlesAborted, int &titlesWarning, int &titlesKO, int &titlesSkipped, int &titlesNotInitialized, std::vector<std::string> &failedTitles);
void showBatchStatusCounters(int titlesOK, int titlesAborted, int titlesWarning, int titlesKO, int titlesSkipped, int titlesNotInitialized, std::vector<std::string> &failedTitles);
std::string getDynamicBackupPath(Title *title, uint8_t slot);
std::string getDynamicBackupBasePath(Title *title);
std::string getDynamicBackupBasePathSGMGX(Title *title);
bool isSGMGXSlot(Title *title, uint8_t slot);
std::string getBatchBackupPath(Title *title, uint8_t slot, const std::string &datetime);
std::string getBatchBackupPathRoot(const std::string &datetime);
std::string getBatchBackupPathRoot(const std::string &backupSet_path_prefix, const std::string &datetime);
std::string getPrivateSavedataSlot(Title *title);
std::string getBackupPath(Title *title, uint8_t slot, eSlotType slot_type);
bool isTitleUsingIdBasedPath(Title *title);
bool isTitleUsingTitleNameBasedPath(Title *title);
bool renameTitleFolder(Title *title);
bool renameAllTitlesFolder(Title *titles, int titlesCount);
bool mkdirAndUnlink(const std::string &path);
bool mergeTitleFolders(Title *title);
enum STR2UINT_ERROR { SUCCESS,
                      OVERFLOW,
                      INCONVERTIBLE };
STR2UINT_ERROR str2uint(uint32_t &i, char const *s, int base = 0);
std::string getSlotFormatType(Title *title, uint8_t slot);
bool checkIfProfileExistsInWiiUAccounts(char const *name);
bool checkIfAllProfilesInFolderExists(const std::string &srcPath);
bool checkIfProfilesInTitleBackupExist(Title *title, uint8_t slot);
void titleListInColumns(std::string &summaryWithTitles, const std::vector<std::string> &failedTitles);
bool updateSaveinfoFile(const std::string &source_saveinfo_file, const std::string &target_saveinfo_file, std::vector<std::string> &source_persistentIDs, std::string &target_persistentID, bool is_all_users);
bool getProfilesInPath(std::vector<std::string> &source_persistentIDs, const fs::path &source_path);
bool updateSaveinfo(Title *title, int8_t source_user, int8_t wiiu_user, eJobType jobType, uint8_t slot, Title *source_title, std::string &errorMessage, int &errorCode);
bool initializeWiiUTitle(Title *title, std::string &errorMessage, int &errorCode);
bool initializeVWiiInjectTitle(Title *title, std::string &errorMessage, int &errorCode);
bool setOwnerAndModeForTitle(Title *title);
bool setLegacyOwnerAndModeForTitle(Title *title);
bool canRestoreDataBin(Title *title, uint8_t slot, eSlotType slot_type, bool interactive);
bool check_data_bin_vs_title_id(Title *title, int slot_or_version, const std::string &gameBackupBasePath);