#include <mii/MiiRepo.h>
#include <mii/WiiMii.h>
#include <mii/WiiUMii.h>
#include <miisavemng.h>
#include <savemng.h>
#include <unistd.h>
#include <utils/Colors.h>
#include <utils/ConsoleUtils.h>
#include <utils/FSUtils.h>
#include <utils/InProgress.h>
#include <utils/LanguageUtils.h>
#include <utils/StatManager.h>

MiiRepo::MiiRepo(const std::string &repo_name, eDBType db_type, eDBKind db_kind, const std::string &path_to_repo, const std::string &backup_folder,
                 const std::string &repo_description, eDBCategory db_category) : repo_name(repo_name), db_type(db_type), db_kind(db_kind),
                                                                                 path_to_repo(path_to_repo), backup_base_path(BACKUP_ROOT + "/" + backup_folder),
                                                                                 repo_description(repo_description), db_category(db_category) {};
MiiRepo::~MiiRepo() {};

static bool remove_folder(const std::string &path) {
    if (FSUtils::checkEntry(path.c_str()) != 2)
        return true;
    return FSUtils::removeDir(path) && rmdir(path.c_str()) == 0;
}

/// @brief Puts new_path in the place of path. If it fails, path is left as it was.
static bool replace_folder(const std::string &new_path, const std::string &path) {
    const std::string old_path = path + ".old";
    if (!remove_folder(old_path) || rename(path.c_str(), old_path.c_str()) != 0)
        return false;
    if (rename(new_path.c_str(), path.c_str()) != 0) {
        rename(old_path.c_str(), path.c_str());
        return false;
    }
    remove_folder(old_path);
    return true;
}

int MiiRepo::backup(int slot, const std::string &tag /*= ""*/) {

    StatManager::disable_all_flags();

    const bool overwrite = !MiiSaveMng::isSlotEmpty(this, slot);
    if (overwrite &&
        !Console::promptConfirm(ST_WARNING, _("Backup found on this slot. Overwrite it?"))) {
        return -1;
    }

    std::string errorMessage{};
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::abortTask = false;
    InProgress::immediateAbort = true;
    InProgress::titleName.assign(this->repo_name);

    std::string srcPath = this->path_to_repo;
    const std::string slotPath = MiiSaveMng::getMiiRepoBackupPath(this, slot);
    // A used slot is replaced only once the new copy is complete.
    std::string dstPath = overwrite ? slotPath + ".new" : slotPath;

    if (savemng::firstSDWrite)
        sdWriteDisclaimer(COLOR_BACKGROUND);

    if ((overwrite && !remove_folder(dstPath)) || !FSUtils::createFolder(dstPath.c_str())) {
        Console::showMessage(ERROR_SHOW, overwrite ? _("%s\nBackup failed. The previous backup in this slot has been kept.") : _("%s\nBackup failed. DO NOT restore from this slot."), this->repo_name.c_str());
        return 8;
    }

    switch (this->db_kind) {
        case ACCOUNT:
        case FOLDER: {
            if (!FSUtils::copyDir(srcPath, dstPath)) {
                if (InProgress::copyErrorsCounter == 0 && InProgress::abortTask == true) {
                    errorMessage.append("\n" + (std::string) _("Backup aborted."));
                    errorCode = -1;
                } else {
                    errorMessage.append("\n" + (std::string) _("Error copying data."));
                    errorCode = 1;
                }
            }
        } break;
        case FILE: {
            size_t last_slash = srcPath.find_last_of("/");
            std::string filename = srcPath.substr(last_slash, std::string::npos);
            std::string db_dstPath = dstPath + filename;

            if (FSUtils::copyFile(srcPath, db_dstPath)) {
                if (this->stadio_sav != nullptr) {
                    std::string path_to_stadio = this->stadio_sav->path_to_stadio;
                    size_t last_slash = path_to_stadio.find_last_of("/");
                    std::string filename = path_to_stadio.substr(last_slash, std::string::npos);
                    std::string stadio_dstPath = dstPath + filename;
                    if (FSUtils::checkEntry(path_to_stadio.c_str()) == 1) {
                        if (!FSUtils::copyFile(path_to_stadio, stadio_dstPath)) {
                            errorMessage.append("\n" + (std::string) _("Warning - Error copying stadio file"));
                            errorCode = 2;
                        }
                    }
                }
            } else {
                errorMessage.append("\n" + (std::string) _("Error copying data."));
                errorCode = 1;
            }


        } break;
        default:;
    }

    if (overwrite) {
        const bool usable = (errorCode == 0 || errorCode == 2);
        if (!usable || !replace_folder(dstPath, slotPath)) {
            remove_folder(dstPath);
            errorMessage = (std::string) _("%s\nBackup failed. The previous backup in this slot has been kept.") + "\n" + errorMessage;
            Console::showMessage(ERROR_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
            return usable ? 1 : errorCode;
        }
    }

    if (errorCode == 0)
        MiiSaveMng::writeMiiMetadata(this, slot, tag, errorCode);
    else {
        if (errorCode == -1) {
            errorMessage = std::string("%s\n") + errorMessage;
            Console::showMessage(WARNING_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
            MiiSaveMng::writeMiiMetadata(this, slot, _("PARTIAL BACKUP"), errorCode);
        }
        if (errorCode == 2) {
            errorMessage = std::string("%s\n") + errorMessage;
            Console::showMessage(WARNING_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
            MiiSaveMng::writeMiiMetadata(this, slot, _("NO STADIO"), errorCode);
        } else {
            errorMessage = (std::string) _("%s\nBackup failed. DO NOT restore from this slot.") + "\n" + errorMessage;
            Console::showMessage(ERROR_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
            MiiSaveMng::writeMiiMetadata(this, slot, _("UNUSABLE SLOT - BACKUP FAILED"), errorCode);
        }
    }
    return errorCode;
}

/// @brief Offers a backup to the next empty slot. If there is none, asks whether to go on without it.
/// @param tag
/// @param failure_message shown if the backup fails
/// @return false if the repo must not be changed
bool MiiRepo::backup_before_change(const std::string &tag, const char *failure_message) {
    int slotb = MiiSaveMng::getEmptySlot(this);
    if (slotb < 0)
        return Console::promptConfirm(ST_WARNING, _("There is no empty slot to back up the current savedata first.\n\nContinue without a backup?"));
    if (!Console::promptConfirm(ST_YES_NO, _("Backup current savedata first to next empty slot?")))
        return true;
    if (this->backup(slotb, tag) == 0)
        return true;
    Console::showMessage(ERROR_SHOW, failure_message);
    return false;
}

int MiiRepo::restore(int slot) {

    StatManager::disable_all_flags();

    std::string errorMessage{};
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::abortTask = false;
    if (this->db_kind == FOLDER)
        InProgress::immediateAbort = true;
    else
        InProgress::immediateAbort = false;
    InProgress::titleName.assign(this->repo_name);

    std::string srcPath = this->backup_base_path + "/" + std::to_string(slot);
    std::string dstPath = this->path_to_repo;

    if (repo_has_data()) {
        if (!backup_before_change(_("pre-Restore backup"), _("Backup Failed - Restore aborted !!")))
            return -1;
    }

    switch (this->db_kind) {
        case FOLDER: {
            if (FSUtils::createFolder(dstPath.c_str())) {
                if (!FSUtils::copyDir(srcPath, dstPath)) {
                    if (InProgress::copyErrorsCounter == 0 && InProgress::abortTask == true) {
                        errorMessage.append("\n" + (std::string) _("Restore aborted."));
                        errorCode = -1;
                    } else {
                        errorMessage.append("\n" + (std::string) _("Error copying data."));
                        errorCode = 1;
                    }
                }
            } else {
                errorMessage.append("\n" + (std::string) _("Error creating folder."));
                errorCode = 16;
            }
        } break;
        case FILE: {
            size_t last_slash = dstPath.find_last_of("/");
            std::string filename = dstPath.substr(last_slash, std::string::npos);
            std::string db_srcPath = srcPath + filename;
            if (FSUtils::copyFile(db_srcPath, dstPath)) {
                FSError fserror;
                if (db_owner != 0) {
                    FSUtils::setOwnerAndMode(db_owner, db_group, db_fsmode, dstPath, fserror);
                    FSUtils::flushVol(dstPath);
                }
                if (this->stadio_sav != nullptr) {
                    std::string path_to_stadio = this->stadio_sav->path_to_stadio;
                    size_t last_slash = path_to_stadio.find_last_of("/");
                    std::string filename = path_to_stadio.substr(last_slash, std::string::npos);
                    std::string stadio_srcPath = srcPath + filename;
                    if (FSUtils::checkEntry(stadio_srcPath.c_str()) == 1) {
                        FSUtils::copyFile(stadio_srcPath, path_to_stadio);
                        if (this->stadio_sav->stadio_owner != 0) {
                            FSUtils::setOwnerAndMode(this->stadio_sav->stadio_owner, this->stadio_sav->stadio_group, this->stadio_sav->stadio_fsmode, path_to_stadio, fserror);
                            FSUtils::flushVol(path_to_stadio);
                        }
                    }
                }
            } else {
                errorMessage.append("\n" + (std::string) _("Error copying data."));
                errorCode = 1;
            }
        } break;
        default:;
    }

    if (errorCode == -1) {
        errorMessage = std::string("%s\n") + errorMessage;
        Console::showMessage(WARNING_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
    } else if (errorCode > 0) {
        errorMessage = (std::string) _("%s\nRestore failed.") + "\n" + errorMessage;
        Console::showMessage(ERROR_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
    }

    this->needs_populate = true;
    return errorCode;
}

int MiiRepo::wipe() {

    StatManager::disable_all_flags();

    std::string errorMessage{};
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::abortTask = false;
    if (this->db_kind == FOLDER)
        InProgress::immediateAbort = true;
    else
        InProgress::immediateAbort = false;
    InProgress::titleName.assign(this->repo_name);

    std::string path = this->path_to_repo;

    if (repo_has_data()) {
        if (!backup_before_change(_("pre-Wipe backup"), _("Backup Failed - Wipe aborted !!")))
            return -1;
    }

    if (savemng::firstSDWrite)
        sdWriteDisclaimer(COLOR_BACKGROUND);

    switch (this->db_kind) {
        case FOLDER: {
            if (!FSUtils::removeDir(path)) {
                if (InProgress::copyErrorsCounter == 0 && InProgress::abortTask == true) {
                    errorMessage.append("\n" + (std::string) _("Wipe aborted."));
                    errorCode = -1;
                } else {
                    errorMessage.append("\n" + (std::string) _("Error wiping data."));
                    errorCode = 1;
                }
            }
        } break;
        case FILE: {
            if (unlink(path.c_str()) == 0) {
                if (this->stadio_sav != nullptr) {
                    std::string path_to_stadio = this->stadio_sav->path_to_stadio;
                    if (FSUtils::checkEntry(path_to_stadio.c_str()) != 0 && unlink(path_to_stadio.c_str()) != 0) {
                        errorMessage.append("\n" + (std::string) _("Error deleting file."));
                        Console::showMessage(ERROR_CONFIRM, _("%s \n Failed to delete file:\n%s\n%s"), this->repo_name.c_str(), path_to_stadio.c_str(), strerror(errno));
                        errorCode += 4;
                    }
                }
            } else {
                errorMessage.append("\n" + (std::string) _("Error deleting file."));
                Console::showMessage(ERROR_CONFIRM, _("%s \n Failed to delete file:\n%s\n%s"), this->repo_name.c_str(), path.c_str(), strerror(errno));
                errorCode += 2;
                FSUtils::flushVol(path);
            }
        } break;
        default:;
    }

    if (errorCode == -1) {
        errorMessage = std::string("%s\n") + errorMessage;
        Console::showMessage(WARNING_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
    } else if (errorCode > 0) {
        errorMessage = (std::string) _("%s\nWipe failed.") + "\n" + errorMessage;
        Console::showMessage(ERROR_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
    }

    this->empty_repo();
    this->needs_populate = true;
    return errorCode;
}

int MiiRepo::initialize() {

    std::string errorMessage{};
    int errorCode = 0;
    InProgress::copyErrorsCounter = 0;
    InProgress::promptedErrorsCounter = 0;
    InProgress::abortCopy = false;
    InProgress::abortTask = false;
    if (this->db_kind == FOLDER)
        InProgress::immediateAbort = true;
    else
        InProgress::immediateAbort = false;
    InProgress::immediateAbort = false;
    InProgress::titleName.assign(this->repo_name);

    std::string path = this->path_to_repo;

    if (repo_has_data()) {
        if (!backup_before_change(_("pre-Initialize backup"), _("Backup Failed - Initialize aborted !!")))
            return -1;
    }

    if (savemng::firstSDWrite)
        sdWriteDisclaimer(COLOR_BACKGROUND);

    switch (this->db_kind) {
        case FOLDER: {
            if (!FSUtils::removeDir(path)) {
                if (InProgress::copyErrorsCounter == 0 && InProgress::abortTask == true) {
                    errorMessage.append("\n" + (std::string) _("Initialize aborted."));
                    errorCode = -1;
                } else {
                    errorMessage.append("\n" + (std::string) _("Error wiping data."));
                    errorCode = 1;
                }
            }
        } break;
        case FILE: {
            if (!this->init_db_file())
                errorCode += 2;
        } break;
        default:;
    }

    if (errorCode == -1) {
        errorMessage = (std::string) _("%s\n") + errorMessage;
        Console::showMessage(WARNING_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
    } else if (errorCode > 0) {
        errorMessage = (std::string) _("%s\nInitialize db failed.") + "\n" + errorMessage;
        Console::showMessage(ERROR_CONFIRM, errorMessage.c_str(), this->repo_name.c_str());
    }

    this->needs_populate = true;
    return errorCode;
}

bool MiiRepo::repopulate_mii(size_t index, MiiData *miidata) {
    Mii *temp = this->miis.at(index);
    this->miis.at(index) = temp->v_populate_mii(miidata->mii_data, this);
    this->miis.at(index)->location_name = temp->location_name;
    this->miis.at(index)->favorite = this->check_if_favorite(miidata);

    delete temp;

    return true;
}

/// @brief look for duplicates in the mii vector associated with the repo (after populating it) and signals them.
/// @return True if vector's repo has duplicates, false otherwhise
bool MiiRepo::mark_duplicates() {
    auto miis = this->miis;
    this->repo_has_duplicated_miis = false;

    for (size_t i = 0; i < miis.size(); i++)
        miis.at(i)->dup_mii_id = false;

    for (size_t i = 0; i < miis.size(); i++) {
        auto mii_i = miis.at(i);
        for (size_t j = i + 1; j < miis.size(); j++) {
            auto mii_j = miis.at(j);
            if (mii_i->hex_timestamp == mii_j->hex_timestamp) {
                if (mii_i->mii_id_flags == mii_j->mii_id_flags) {
                    if (mii_i->device_hash == mii_j->device_hash) {
                        mii_i->dup_mii_id = true;
                        mii_j->dup_mii_id = true;
                        this->repo_has_duplicated_miis = true;
                        break;
                    }
                }
            }
        }
    }
    return this->repo_has_duplicated_miis;
}

bool MiiRepo::check_if_miiid_exists(MiiData *miidata) {

    uint32_t mii_id_timestamp = miidata->get_timestamp();

    for (const auto &mii : this->miis) {
        if (mii->hex_timestamp == mii_id_timestamp) {
            uint8_t mii_id_flags = miidata->get_miid_flags();
            if (mii->mii_id_flags == mii_id_flags) {
                std::string device_hash = miidata->get_device_hash();
                if (mii->device_hash == device_hash)
                    return true;
            }
        }
    }

    return false;
}

bool MiiRepo::test_list_repo() {

    for (const auto &mii : this->miis) {
        Console::showMessage(OK_SHOW, "name: %s - creator: %s - ts: %s\n", mii->mii_name.c_str(), mii->creator_name.c_str(), mii->timestamp.c_str());
    }

    return true;
}

void MiiRepo::setStadioSav(MiiStadioSav *stadio_sav) {
    this->stadio_sav = stadio_sav;
    stadio_sav->setAccountRepo(this);
};


bool MiiRepo::repo_has_data() {
    bool repoHasData = false;
    switch (this->db_kind) {
        case MiiRepo::eDBKind::ACCOUNT:
        case MiiRepo::eDBKind::FOLDER: {
            if (FSUtils::checkEntry(this->path_to_repo.c_str()) == 2)
                if (!FSUtils::folderEmpty(this->path_to_repo.c_str()))
                    repoHasData = true;
        } break;
        case MiiRepo::eDBKind::FILE: {
            if (FSUtils::checkEntry(this->path_to_repo.c_str()) == 1)
                repoHasData = true;
        } break;
        default:;
    }
    return repoHasData;

}