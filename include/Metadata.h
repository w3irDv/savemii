#pragma once

#include "miisavemng.h"
#include <BackupSetList.h>
#include <cstdint>
#include <jansson.h>
#include <mii/Mii.h>
#include <savemng.h>
#include <string>
#include <utils/AmbientConfig.h>

class Metadata {
public:
    Metadata(Title *title, uint8_t s) : highID(title->highID),
                                        lowID(title->lowID),
                                        vWiiHighID(title->vWiiHighID),
                                        vWiiLowID(title->vWiiLowID),
                                        slot(s),
                                        path(getDynamicBackupPath(title, slot).append("/savemiiMeta.json")),
                                        Date({}),
                                        storage({}),
                                        serialId(AmbientConfig::unknownSerialId),
                                        tag({}),
                                        backupFormat({}) { strlcpy(this->shortName, title->shortName, 256); }

    Metadata(Title *title, uint8_t s, const std::string &datetime) : highID(title->highID),
                                                                     lowID(title->lowID),
                                                                     vWiiHighID(title->vWiiHighID),
                                                                     vWiiLowID(title->vWiiLowID),
                                                                     slot(s),
                                                                     path(getBatchBackupPath(title, slot, datetime).append("/savemiiMeta.json")),
                                                                     Date({}),
                                                                     storage({}),
                                                                     serialId(AmbientConfig::unknownSerialId),
                                                                     tag({}) { strlcpy(this->shortName, title->shortName, 256); }
    // guess date from batchBackupRoot, to infer a savemiiMeta.json for <1.6.4 batchBackups
    Metadata(const std::string &path) : storage({}),
                                        serialId(AmbientConfig::unknownSerialId),
                                        tag({}) {
        Date = path.substr(path.length() - 17, 17);
        if (Date.substr(0, 2) != "20")
            Date = "";
        this->path = path + ("/savemiiMeta.json");
    }

    Metadata(const std::string &datetime, const std::string &storage, const std::string &serialId, const std::string &tag) : Date(datetime),
                                                                                                                             storage(storage),
                                                                                                                             serialId(serialId),
                                                                                                                             tag(tag) {
        path = getBatchBackupPathRoot(datetime) + "/savemiiMeta.json";
    }

    Metadata(const std::string &backupSet_path_prefix, const std::string &datetime, const std::string &storage, const std::string &serialId, const std::string &tag) : Date(datetime),
                                                                                                                                                                       storage(storage),
                                                                                                                                                                       serialId(serialId),
                                                                                                                                                                       tag(tag) {
        path = getBatchBackupPathRoot(backupSet_path_prefix, datetime) + "/savemiiMeta.json";
    }


    Metadata(MiiRepo *mii_repo, uint8_t slot) : slot(slot),
                                                path(MiiSaveMng::getMiiRepoBackupPath(mii_repo, slot).append("/savemiiMeta.json")),
                                                serialId(AmbientConfig::thisConsoleSerialId), repo_name(mii_repo->repo_name) {};

    bool read();
    bool write(bool show_errors = true);
    std::string simpleFormat();
    std::string get();
    bool set(const std::string &date, bool isUSB);
    bool set(const std::string &date, const std::string &source);
    std::string getDate() { return Date; };
    std::string getTag() { return tag; };
    std::string getSerialId() { return serialId; };
    uint32_t getVWiiHighID() { return this->vWiiHighID; };
    uint32_t getHighID() { return this->highID; };
    uint32_t getLowID() { return this->lowID; };
    int getBackupHealth() { return this->backupHealth; };
    bool isIncomplete() const;
    char *getShortName() { return shortName; };
    void setTag(const std::string &tag_) { this->tag = tag_; };
    void setBackupFormat(eBackupFormat backup_format) { backupFormat.assign(backup_format == FILES ? "FILES" : "DATA_BIN"); };
    void setHighID(uint32_t highID) { this->highID = highID; };
    void setLowID(uint32_t lowID) { this->lowID = lowID; };
    void setDate(const std::string &Date) { this->Date = Date; };
    void setStorage(const std::string &storage) { this->storage = storage; };
    void setSerialId(const std::string &serialId) { this->serialId = serialId; };
    void setTitleName(const std::string &titleName) { strlcpy(this->shortName, titleName.c_str(), 256); };
    void setBackupHealth(int backupHealth) { this->backupHealth = backupHealth; }


    /// @brief Repo that the slot is a backup of. Empty after read_mii() if it is not known
    std::string getRepoName() { return this->repo_name; };
    bool read_mii();
    bool write_mii();

private:
    uint32_t highID = 0;
    uint32_t lowID = 0;
    uint32_t vWiiHighID = 0;
    uint32_t vWiiLowID = 0;
    char shortName[256] = {0};
    uint8_t slot = 0;
    std::string path{};

    std::string Date{};
    std::string storage{};
    std::string serialId{};
    std::string tag{};

    std::string backupFormat{};

    int backupHealth = 0;

    std::string repo_name{};
};
