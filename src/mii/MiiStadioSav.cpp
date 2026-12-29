#include <coreinit/time.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mii/MiiStadioSav.h>
#include <mii/WiiUMii.h>
#include <unistd.h>
#include <utils/ConsoleUtils.h>
#include <utils/FSUtils.h>
#include <utils/LanguageUtils.h>

//#define BYTE_ORDER__LITTLE_ENDIAN

namespace fs = std::filesystem;

MiiStadioSav::MiiStadioSav(const std::string &stadio_name,
                           const std::string &path_to_stadio, const std::string &backup_folder, const std::string &stadio_description) : stadio_name(stadio_name), path_to_stadio(path_to_stadio), backup_folder(backup_folder), stadio_description(stadio_description) {
    set_stadio_fsa_metadata();
};

// STADIO

MiiStadioSav::~MiiStadioSav() {
    this->empty_stadio();
    if (stadio_buffer != nullptr)
        free(stadio_buffer);
};

bool MiiStadioSav::empty_stadio() {

    // STADIO
    this->stadio_empty_frames.clear(); // needed?

    return true;
}

bool MiiStadioSav::set_stadio_fsa_metadata() {
    stadio_group = WiiUMiiData::STADIO::STADIO_GROUP;
    stadio_fsmode = (FSMode) WiiUMiiData::STADIO::STADIO_FSMODE;
    stadio_owner = WiiUMiiData::STADIO::STADIO_OWNER; // defaults to 0, we will change it to the right uid only if updating the miimaker db
                                                      // othewise, default savemii uid will be fine

    if (path_to_stadio.find("fs:/vol/") != std::string::npos) // default is ok for SD  (probably it is a test file)
        return false;
    size_t mii_make_id_pos = path_to_stadio.find("/save/00050010/1004a"); // mii maker savepath, region independent part
    if (mii_make_id_pos == std::string::npos)
        mii_make_id_pos = path_to_stadio.find("/save/00050010/1004A"); // just in case ...
    if (mii_make_id_pos != std::string::npos) {
        std::string mii_maker_id = path_to_stadio.substr(mii_make_id_pos + 15, 8);
        uint64_t owner;
        try {
            owner = stoull(mii_maker_id, nullptr, 16);
        } catch (...) {
            return false;
        }
        stadio_owner = owner;
        return true;
    }
    return false; // no matching, we let db_owner be 0
}


uint8_t *MiiStadioSav::find_mii_id_in_stadio(MiiData *miidata) {

    for (size_t i = 0; i < WiiUMiiData::DB::MAX_MIIS; i++) {
        uint8_t *location_to_check = stadio_buffer + WiiUMiiData::STADIO::STADIO_MIIS_OFFSET + i * WiiUMiiData::STADIO::STADIO_MII_SIZE;
        if (memcmp(miidata->mii_data + WiiUMiiData::MII_ID_OFFSET, location_to_check + 0x10, WiiUMiiData::MII_ID_SIZE) == 0) {
            return location_to_check;
        }
    }
    return nullptr;
}

uint8_t *MiiStadioSav::find_account_mii_id_in_stadio(MiiData *miidata) {

    for (size_t i = 0; i < WiiUMiiData::STADIO::STADIO_MAX_ACCOUNT_MIIS; i++) {
        uint8_t *location_to_check = stadio_buffer + WiiUMiiData::STADIO::STADIO_ACCOUNT_MIIS_OFFSET + i * WiiUMiiData::STADIO::STADIO_MII_SIZE;
        if (memcmp(miidata->mii_data + WiiUMiiData::MII_ID_OFFSET, location_to_check + 0x10, WiiUMiiData::MII_ID_SIZE) == 0) {
            return location_to_check;
        }
    }
    return nullptr;
}

/// @brief If a miid changes, stadio entry for the old miiiid must be updated
/// @param old_miidata
/// @param new_miidata
/// @return true if updated, false if stadio_buffer is not initialized or not found
bool MiiStadioSav::update_mii_id_in_stadio(MiiData *old_miidata, MiiData *new_miidata) {

    if (stadio_buffer == nullptr)
        return false;

    uint8_t *old_location = find_mii_id_in_stadio(old_miidata);
    if (old_location == nullptr)
        return false;

    memcpy(old_location + 0x10, new_miidata->mii_data + WiiUMiiData::MII_ID_OFFSET, WiiUMiiData::MII_ID_SIZE);

    return true;
}

/// @brief Delete a mii_id from stadio
/// @param miidata
/// @return true if not found or wiped, false if stadio_buffer is not initialized
bool MiiStadioSav::delete_mii_id_from_stadio(MiiData *miidata) {
    if (stadio_buffer == nullptr)
        return false;

    uint8_t *location = find_mii_id_in_stadio(miidata);
    if (location == nullptr)
        return true;

    memset(location, 0, WiiUMiiData::STADIO::STADIO_MII_SIZE);
    if (stadio_alive_miis_counter > 0)
        stadio_alive_miis_counter--;
    stadio_last_update_counter++;

    return true;
}


/// @brief If an account miid changes, stadio entry for the old miiiid must be updated
/// @param old_miidata
/// @param new_miidata
/// @return true if not found or updated, false if stadio_buffer is not initialized
bool MiiStadioSav::update_account_mii_id_in_stadio(MiiData *old_miidata, MiiData *new_miidata) {

    if (stadio_buffer == nullptr)
        return false;

    uint8_t *old_location = find_account_mii_id_in_stadio(old_miidata);
    if (old_location == nullptr)
        return true;

    memcpy(old_location + 0x10, new_miidata->mii_data + WiiUMiiData::MII_ID_OFFSET, WiiUMiiData::MII_ID_SIZE);

    return true;
}

bool MiiStadioSav::find_stadio_empty_frame(uint16_t &frame, eDBKind source_mii_repo_kind /*= FFL*/) {

    switch (source_mii_repo_kind) {
        case FFL:
            for (size_t i = stadio_last_empty_frame_index; i < WiiUMiiData::DB::MAX_MIIS; i++) {
                if (stadio_empty_frames.at(i)) {
                    frame = (uint16_t) i;
                    stadio_last_empty_frame_index = i + 1;
                    return true;
                }
            }
            break;
        case ACCOUNT:
            // irrelevant
            frame = 1;
            return true;
            break;
        default:;
    }
    return false;
}

bool MiiStadioSav::open_and_load_stadio() {

    bool populate_with_ffl_miis = false;
    std::string db_filepath = this->path_to_stadio;

    if (FSUtils::checkEntry(db_filepath.c_str()) == 0) {
        if (Console::promptConfirm(ST_WARNING, _("stadio.sav DB not found. Do you want to create one from existing associated FFL and ACCOUNT repos?"))) {
            if (this->init_stadio_file())
                populate_with_ffl_miis = true;
        } else
            return false;
    }

    std::ifstream db_file;
    db_file.open(db_filepath.c_str(), std::ios_base::binary);
    if (!db_file.is_open()) {
        Console::showMessage(ERROR_CONFIRM, _("Error opening file \n%s\n\n%s"), db_filepath.c_str(), strerror(errno));
        return false;
    }
    size_t size = std::filesystem::file_size(std::filesystem::path(db_filepath));

    if (size < WiiUMiiData::STADIO::STADIO_SIZE) {
        Console::showMessage(ERROR_CONFIRM, _("%s\n\nUnexpected size for a DB file: %d. Expected %d bytes or more."), db_filepath.c_str(), size, WiiUMiiData::STADIO::STADIO_SIZE);
        return false;
    }

    if (stadio_buffer == nullptr)
        stadio_buffer = (uint8_t *) MiiData::allocate_memory(size);

    if (stadio_buffer == nullptr) {
        Console::showMessage(ERROR_CONFIRM, _("%s\n\nCannot create memory buffer for reading the DB data"), db_filepath.c_str());
        return false;
    }

    db_file.read((char *) stadio_buffer, size);
    if (db_file.fail()) {
        Console::showMessage(ERROR_CONFIRM, _("Error reading file \n%s\n\n%s"), db_filepath.c_str(), strerror(errno));
        db_file.close();
        goto free_after_fail;
    }

    if (memcmp(stadio_buffer, WiiUMiiData::STADIO::STADIO_MAGIC, 3) != 0) {
        Console::showMessage(ERROR_CONFIRM, _("Error reading db\n%s\nWrong magic number."), db_filepath.c_str());
        db_file.close();
        goto free_after_fail;
    }

    db_file.close();
    if (db_file.fail()) {
        Console::showMessage(ERROR_CONFIRM, _("Error closing file \n%s\n\n%s"), db_filepath.c_str(), strerror(errno));
        goto free_after_fail;
    }

    memcpy(&stadio_last_update_counter, stadio_buffer + 0x18, 4);
    memcpy(&stadio_last_mii_index, stadio_buffer + WiiUMiiData::STADIO::STADIO_GLOBALS_OFFSET, 8);
    memcpy(&stadio_last_mii_update, stadio_buffer + WiiUMiiData::STADIO::STADIO_GLOBALS_OFFSET + 8, 8);
    memcpy(&stadio_max_alive_miis, stadio_buffer + WiiUMiiData::STADIO::STADIO_GLOBALS_OFFSET + 0x10, 4);
#ifdef BYTE_ORDER__LITTLE_ENDIAN
    stadio_last_update_counter = __builtin_bswap32(stadio_last_update_counter);
    stadio_last_mii_index = __builtin_bswap64(stadio_last_mii_index);
    stadio_last_mii_update = __builtin_bswap64(stadio_last_mii_update);
    stadio_max_alive_miis = __builtin_bswap32(stadio_max_alive_miis);
#endif

    // assign (not push_back): clears and sizes to exactly MAX_MIIS so reloads on the
    // process-lifetime singleton stadio don't keep growing the vector.
    stadio_empty_frames.assign(WiiUMiiData::DB::MAX_MIIS, true);
    stadio_alive_miis_counter = 0;

    {
        uint8_t zero[10] = {0};
        for (size_t location = 0; location < WiiUMiiData::DB::MAX_MIIS; location++) {
            uint8_t *mii_offset = stadio_buffer + WiiUMiiData::STADIO::STADIO_MIIS_OFFSET + location * WiiUMiiData::STADIO::STADIO_MII_SIZE;
            ;
            uint8_t *frame_offset = mii_offset + 0x1A;
            uint16_t frame;
            if (memcmp(mii_offset + 0x10, &zero, 10) == 0)
                continue;
            memcpy(&frame, frame_offset, 2);
#ifdef BYTE_ORDER__LITTLE_ENDIAN
            frame = __builtin_bswap16(frame);
#endif
            if (frame < WiiUMiiData::DB::MAX_MIIS) {
                stadio_empty_frames.at(frame) = false;
                stadio_alive_miis_counter++;
            }
        }
    }

    pose = pseudo_random_initial_pose();

    if (populate_with_ffl_miis) {
        populate_stadio_sav_with_ffl_miis();
        persist_stadio();
    }
    return true;

free_after_fail:
    free(stadio_buffer);
    stadio_buffer = nullptr;
    return false;
}


void MiiStadioSav::update_global_counters() {

    uint64_t timestamp = OSGetTime();
#ifdef BYTE_ORDER__LITTLE_ENDIAN
    timestamp = __builtin_bswap64(timestamp);
    stadio_last_update_counter = __builtin_bswap32(stadio_last_update_counter);
    stadio_last_mii_index = __builtin_bswap64(stadio_last_mii_index);
    stadio_last_mii_update = __builtin_bswap64(stadio_last_mii_update);
    stadio_max_alive_miis = __builtin_bswap32(stadio_max_alive_miis);
#endif
    memcpy(stadio_buffer + 0x10, &timestamp, 8);
    memcpy(stadio_buffer + 0x18, &stadio_last_update_counter, 4);
    memcpy(stadio_buffer + WiiUMiiData::STADIO::STADIO_GLOBALS_OFFSET, &stadio_last_mii_index, 8);
    memcpy(stadio_buffer + WiiUMiiData::STADIO::STADIO_GLOBALS_OFFSET + 8, &stadio_last_mii_update, 8);
    memcpy(stadio_buffer + WiiUMiiData::STADIO::STADIO_GLOBALS_OFFSET + 0x10, &stadio_max_alive_miis, 4);
#ifdef BYTE_ORDER__LITTLE_ENDIAN
    timestamp = __builtin_bswap64(timestamp);
    stadio_last_update_counter = __builtin_bswap32(stadio_last_update_counter);
    stadio_last_mii_index = __builtin_bswap64(stadio_last_mii_index);
    stadio_last_mii_update = __builtin_bswap64(stadio_last_mii_update);
    stadio_max_alive_miis = __builtin_bswap32(stadio_max_alive_miis);
#endif
}

bool MiiStadioSav::persist_stadio() {

    if (this->stadio_buffer == nullptr)
        return false;

    this->update_global_counters();

    std::string db_filepath = this->path_to_stadio;

    std::string tmp_db_filepath = db_filepath + "t";
    unlink(tmp_db_filepath.c_str());
    std::ofstream tmp_db_file;
    tmp_db_file.open(tmp_db_filepath.c_str(), std::ios_base::binary);
    if (tmp_db_file.fail()) {
        Console::showMessage(ERROR_CONFIRM, _("Error opening file \n%s\n\n%s"), tmp_db_filepath.c_str(), strerror(errno));
        goto cleanup_after_io_error;
    }
    tmp_db_file.write((char *) stadio_buffer, WiiUMiiData::STADIO::STADIO_SIZE);
    if (tmp_db_file.fail()) {
        Console::showMessage(ERROR_CONFIRM, _("Error writing file\n\n%s\n\n%s"), tmp_db_filepath.c_str(), strerror(errno));
        tmp_db_file.close();
        goto cleanup_after_io_error;
    }

    tmp_db_file.close();
    if (tmp_db_file.fail()) {
        Console::showMessage(ERROR_CONFIRM, _("Error closing file \n%s\n\n%s"), tmp_db_filepath.c_str(), strerror(errno));
        goto cleanup_after_io_error;
    }

    FSError fserror;
    if (stadio_owner != 0)
        if (!FSUtils::setOwnerAndMode(stadio_owner, stadio_group, stadio_fsmode, tmp_db_filepath, fserror))
            goto cleanup_after_io_error;

    if (unlink(db_filepath.c_str()) == 0) {
        if (FSUtils::slc_resilient_rename(tmp_db_filepath, db_filepath) == 0) {
            if (stadio_owner != 0)
                FSUtils::flushVol(db_filepath);
            return true;
            //return false  //CHAOS;
        } else { // the worst has happened
            Console::showMessage(ERROR_CONFIRM, _("Error renaming file \n%s\n\n%s"), tmp_db_filepath.c_str(), strerror(errno));
            Console::showMessage(ERROR_CONFIRM, _("Unrecoverable Error - Please restore db from a Backup"));
            goto cleanup_managing_real_db;
        }
    } else {
        if (FSUtils::checkEntry(db_filepath.c_str()) == 1) {
            Console::showMessage(WARNING_CONFIRM, _("Error removing db file %s\n\n%s\n\n"), db_filepath.c_str(), strerror(errno));
            goto cleanup_after_io_error;
        } else {
            Console::showMessage(ERROR_CONFIRM, _("Error removing db file %s\n\n%s\n\n"), db_filepath.c_str(), strerror(errno));
            Console::showMessage(ERROR_CONFIRM, _("Unrecoverable Error - Please restore db from a Backup"));
            goto cleanup_managing_real_db;
        }
    }

cleanup_after_io_error:
    Console::showMessage(ERROR_CONFIRM, _("Error managing temporal db %s\n\nNo action has been made over real mii db."), tmp_db_filepath.c_str());
cleanup_managing_real_db:
    unlink(tmp_db_filepath.c_str());
    if (stadio_owner != 0)
        FSUtils::flushVol(db_filepath);
    return false;
}

uint8_t *MiiStadioSav::find_stadio_empty_location(eDBKind source_mii_repo_kind) {
    uint8_t zero[10] = {0};

    size_t max_miis;
    uint32_t stadio_mii_offset;
    size_t current_kind_stadio_last_empty_location;

    switch (source_mii_repo_kind) {
        case ACCOUNT:
            max_miis = WiiUMiiData::STADIO::STADIO_MAX_ACCOUNT_MIIS;
            stadio_mii_offset = WiiUMiiData::STADIO::STADIO_ACCOUNT_MIIS_OFFSET;
            current_kind_stadio_last_empty_location = ACCOUNT_stadio_last_empty_location;
            break;
        case FFL:
            max_miis = WiiUMiiData::DB::MAX_MIIS;
            stadio_mii_offset = WiiUMiiData::STADIO::STADIO_MIIS_OFFSET;
            current_kind_stadio_last_empty_location = FFL_stadio_last_empty_location;
            break;
        default:
            return nullptr;
    }

    for (size_t i = current_kind_stadio_last_empty_location; i < max_miis; i++) {
        uint8_t *location_to_check = stadio_buffer + stadio_mii_offset + i * WiiUMiiData::STADIO::STADIO_MII_SIZE;
        if (memcmp(location_to_check + 0x10, &zero, WiiUMiiData::MII_ID_SIZE) == 0) {
            if (source_mii_repo_kind == ACCOUNT)
                ACCOUNT_stadio_last_empty_location = i + 1;
            else
                FFL_stadio_last_empty_location = i + 1;
            return location_to_check;
        }
    }
    return nullptr;
}

bool MiiStadioSav::import_miidata_in_stadio(MiiData *miidata, eDBKind source_mii_repo_kind /*= FFL*/) {

    if (stadio_buffer == nullptr)
        return false;

    uint8_t *empty_slot_offset = find_stadio_empty_location(source_mii_repo_kind);

    if (empty_slot_offset == nullptr) {
        Console::showMessage(ERROR_CONFIRM, _("Cannot find an EMPTY location for the mii in the STADIO db"));
        return false;
    }

    uint16_t frame;
    if (!find_stadio_empty_frame(frame, source_mii_repo_kind)) {
        Console::showMessage(ERROR_CONFIRM, _("Cannot find an EMPTY frame for the mii in the STADIO db"));
        return false;
    }


    memset(empty_slot_offset, 0, WiiUMiiData::STADIO::STADIO_MII_SIZE);

    memcpy(empty_slot_offset + 0x10, miidata->mii_data + WiiUMiiData::MII_ID_OFFSET, WiiUMiiData::MII_ID_SIZE);

    memset(empty_slot_offset + 0x1C, pose++ % 14, 1);
    if (source_mii_repo_kind == FFL)
        stadio_alive_miis_counter++;

    stadio_last_update_counter++;
    stadio_last_mii_index++;
    stadio_last_mii_update++;
    if (stadio_alive_miis_counter > stadio_max_alive_miis)
        stadio_max_alive_miis = stadio_alive_miis_counter;
#ifdef BYTE_ORDER__LITTLE_ENDIAN
    stadio_last_mii_index = __builtin_bswap64(stadio_last_mii_index);
    stadio_last_mii_update = __builtin_bswap64(stadio_last_mii_update);
    frame = __builtin_bswap16(frame);
#endif

    memcpy(empty_slot_offset, &stadio_last_mii_index, 8);
    memcpy(empty_slot_offset + 8, &stadio_last_mii_update, 8);
    memcpy(empty_slot_offset + 0x1A, &frame, 2);

#ifdef BYTE_ORDER__LITTLE_ENDIAN
    stadio_last_mii_index = __builtin_bswap64(stadio_last_mii_index);
    stadio_last_mii_update = __builtin_bswap64(stadio_last_mii_update);
#endif


    return true;
}

/**
 * @brief Add minimal fields in stadio.sav and all Account miis
 * 
 * @return true 
 * @return false 
 */
bool MiiStadioSav::fill_empty_stadio_file() {

    mempcpy(stadio_buffer, WiiUMiiData::STADIO::STADIO_MAGIC, 3);
    memset(stadio_buffer + 5, 1, 1); // doesn't seems to change
    memset(stadio_buffer + 7, 5, 1); // doesn't seems to change

    uint64_t timestamp = OSGetTime();
#ifdef BYTE_ORDER__LITTLE_ENDIAN
    timestamp = __builtin_bswap64(timestamp);
#endif
    memcpy(stadio_buffer + 0x10, &timestamp, 8);
#ifdef BYTE_ORDER__LITTLE_ENDIAN
    timestamp = __builtin_bswap64(timestamp);
#endif

    stadio_last_update_counter = 1;
    memset(stadio_buffer + 0x1B, 1, 1); // this is incremented every time the db is modified

    // Disable some one-time messages
    memset(stadio_buffer + 0x1C, 1, 1); // if 0, welcome MiiMaker screens are shown, if 1 , they are skipped
    memset(stadio_buffer + 0x40, 1, 1); // if 0, "You can save up to 3000 miis ..." message, if 1 , skipped
    memset(stadio_buffer + 0x43, 1, 1); // if 0, "Choose features to create ..." message, if 1 , skipped
    memset(stadio_buffer + 0x44, 1, 1); // if 0, "Mii characters with inappropriate names ...", if 1 , skipped

    memset(stadio_buffer + 0x33117, 0x3B, 1); // Set to this value every time the db is modified

    // Add Acoount MiiRepos
    if (this->account_repo != nullptr) {
        if (FSUtils::checkEntry(account_repo->path_to_repo.c_str()) == 2) {
            if (account_repo->needs_populate == true) {
                if (!account_repo->populate_repo()) {
                    Console::showMessage(WARNING_CONFIRM, _("Warning: unable to populate Account repo. Non-critical error, you can continue"));
                    return false;
                }
            }
        } else {
            return true; // We silently continue if the Account repo does not exist (probably FFL_C case)
        }
        for (size_t mii_index = 0; mii_index < account_repo->miis.size(); mii_index++) {
            MiiData *mii_data = account_repo->extract_mii_data(mii_index);
            if (mii_data != nullptr) {
                if (!this->import_miidata_in_stadio(mii_data, ACCOUNT))
                    Console::showMessage(WARNING_SHOW, _("Warning: unable to import mii %s in STADIO. Non-critical error, you can continue"), account_repo->miis.at(mii_index)->mii_name.c_str());
                delete mii_data;
            } else {
                Console::showMessage(WARNING_SHOW, _("Warning: unable to extract MiiData for %s (by %s). Non-critical error, you can continue"), account_repo->miis[mii_index]->mii_name.c_str(), account_repo->miis[mii_index]->creator_name.c_str());
            }
        }
    }
    return true;
}

bool MiiStadioSav::init_stadio_file() {
    std::string db_filepath = this->path_to_stadio;

    if (stadio_buffer != nullptr)
        free(stadio_buffer);
    stadio_buffer = (uint8_t *) MiiData::allocate_memory(WiiUMiiData::STADIO::STADIO_SIZE);

    if (stadio_buffer == nullptr) {
        Console::showMessage(ERROR_CONFIRM, _("%s\n\nCannot create memory buffer for initializing the DB data"), db_filepath.c_str());
        return false;
    }

    stadio_last_update_counter = 0;
    stadio_last_mii_index = 0;
    stadio_last_mii_update = 0;
    stadio_max_alive_miis = 0;

    FFL_stadio_last_empty_location = 0;
    ACCOUNT_stadio_last_empty_location = 0;
    stadio_last_empty_frame_index = 0;

    // reset in-memory occupancy bookkeeping so it matches the freshly emptied stadio.
    // Otherwise these keep pre-init values until the next open_and_load_stadio.
    stadio_empty_frames.assign(WiiUMiiData::DB::MAX_MIIS, true);
    stadio_alive_miis_counter = 0;

    this->fill_empty_stadio_file();

    this->update_global_counters();

    unlink(db_filepath.c_str());
    std::ofstream db_file;
    db_file.open(db_filepath.c_str(), std::ios_base::binary);
    if (db_file.fail()) {
        Console::showMessage(ERROR_CONFIRM, _("Error opening file \n%s\n\n%s"), db_filepath.c_str(), strerror(errno));
        goto cleanup_after_io_error;
    }
    db_file.write((char *) stadio_buffer, WiiUMiiData::STADIO::STADIO_SIZE);
    if (db_file.fail()) {
        Console::showMessage(ERROR_CONFIRM, _("Error writing file\n\n%s\n\n%s"), db_filepath.c_str(), strerror(errno));
        db_file.close();
        goto cleanup_after_io_error;
    }

    db_file.close();
    if (db_file.fail()) {
        Console::showMessage(ERROR_CONFIRM, _("Error closing file \n%s\n\n%s"), db_filepath.c_str(), strerror(errno));
        goto cleanup_after_io_error;
    }

    FSError fserror;
    if (stadio_owner != 0) {
        if (!FSUtils::setOwnerAndMode(stadio_owner, stadio_group, stadio_fsmode, db_filepath, fserror))
            goto cleanup_after_io_error;
        FSUtils::flushVol(db_filepath);
    }
    return true;

cleanup_after_io_error:
    free(stadio_buffer);
    stadio_buffer = nullptr;
    if (stadio_owner != 0)
        FSUtils::flushVol(db_filepath);
    return false;
}

uint8_t MiiStadioSav::pseudo_random_initial_pose() {
    return (uint8_t) (OSGetTick() % 14);
}

/**
 * @brief add FFL miis to stadio.sav
 * 
 * @return true 
 * @return false 
 */
bool MiiStadioSav::populate_stadio_sav_with_ffl_miis() {
    // Add FFL miis
    if (this->file_repo != nullptr) {
        if (FSUtils::checkEntry(file_repo->path_to_repo.c_str()) == 1) {
            if (file_repo->needs_populate == true) {
                if (!file_repo->populate_repo()) {
                    Console::showMessage(WARNING_CONFIRM, _("Warning: unable to populate FFL repo. Non-critical error, you can continue"));
                    return false;
                }
            }
        } else {
            return true; // We silently return if the File repo does not exist
        }
        for (size_t mii_index = 0; mii_index < file_repo->miis.size(); mii_index++) {
            MiiData *mii_data = file_repo->extract_mii_data(mii_index);
            if (mii_data != nullptr) {
                if (!this->import_miidata_in_stadio(mii_data, FFL))
                    Console::showMessage(WARNING_SHOW, _("Warning: unable to import mii %s in STADIO. Non-critical error, you can continue"), file_repo->miis.at(mii_index)->mii_name.c_str());
                delete mii_data;
            } else {
                Console::showMessage(WARNING_SHOW, _("Warning: unable to extract MiiData for %s (by %s). Non-critical error, you can continue"), file_repo->miis[mii_index]->mii_name.c_str(), file_repo->miis[mii_index]->creator_name.c_str());
            }
        }
    }

    return true;
}