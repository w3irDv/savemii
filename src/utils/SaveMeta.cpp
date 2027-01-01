#include <algorithm>
#include <cerrno>
#include <coreinit/filesystem_fsa.h>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <utils/AccountUtils.h>
#include <utils/ConsoleUtils.h>
#include <utils/FSUtils.h>
#include <utils/LanguageUtils.h>
#include <utils/SaveMeta.h>
#include <utils/StringUtils.h>

const uint32_t metaOwnerId = 0x100000f6;
const uint32_t metaGroupId = 0x400;

static std::string getTitleMetaPath(const Title *title, bool isUSB, uint32_t highID) {
    return StringUtils::stringFormat("%s/%s/title/%08x/%08x/meta", isUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:", title->is_WiiUSysTitle ? "sys" : "usr", highID, title->applicationID());
}

/// @brief The folder with the meta.xml and the icon that the console copies to the save of a title: the one of its update, if there is one.
/// A game that is not installed in the storage of its save, such as a disc, can have them in the other storage
/// @return empty if there is none
static std::string findMetaTitlePath(const Title *title) {
    for (bool isUSB : {title->isTitleOnUSB, !title->isTitleOnUSB}) {
        if (isUSB && FSUtils::getUSB().empty())
            continue;
        for (uint32_t highID : {title->highID == 0x00050000 ? 0x0005000e : title->highID, title->highID}) {
            const std::string path = getTitleMetaPath(title, isUSB, highID);
            if (FSUtils::checkEntry((path + "/meta.xml").c_str()) == 1 && FSUtils::checkEntry((path + "/iconTex.tga").c_str()) == 1)
                return path;
        }
    }
    return "";
}

/// @brief A title that is not installed in the storage of its save is only in the list because of the meta.xml of the save
/// @return the question before a wipe of the metadata. Empty if the title is installed
std::string getWarningOfMetadataWipe(const Title *title) {
    if (title->is_Wii || title->noFwImg || FSUtils::checkEntry((getTitleMetaPath(title, title->isTitleOnUSB, title->highID) + "/meta.xml").c_str()) == 1)
        return "";
    return StringUtils::stringFormat(_("This game is not installed in %s."), title->isTitleOnUSB ? "USB" : "NAND") + "\n\n" +
           (findMetaTitlePath(title).empty() ? _("The next time that you open SaveMii, the title will not be in the list, not even after a restore, until you start the game once.")
                                             : _("After the wipe, restore a backup before you close SaveMii, or start the game once. If not, the title will not be in the list the next time.")) +
           "\n\n" + _("Continue?");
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

static bool getProfilesInPath(std::vector<std::string> &source_persistentIDs, const fs::path &source_path) {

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

static bool updateSaveinfoFile(const std::string &source_saveinfo_file, const std::string &target_saveinfo_file, std::vector<std::string> &source_persistentIDs, std::string &target_persistentID, bool is_all_users) {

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

        const auto has_account = [](const std::string &line) { return line.find("<account") != std::string::npos; };
        if (target_saveinfo.size() == 0) { // read target saveinfo only once
            errno = 0;
            std::ifstream ifsDstSaveinfo(target_saveinfo_file);
            if (ifsDstSaveinfo.is_open()) {
                std::string line;
                while (std::getline(ifsDstSaveinfo, line))
                    target_saveinfo.push_back(line);
                if (std::ranges::none_of(target_saveinfo, has_account)) { // without profiles, the console writes <info />
                    target_saveinfo.clear();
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
    const std::string path = isUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save";

    const std::string metaTitlePath = findMetaTitlePath(title);
    const std::string metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta", path.c_str(), highID, lowID);
    const std::string titleSavePath = StringUtils::stringFormat("%s/%08x/%08x", path.c_str(), highID, lowID);
    const std::string userPath = StringUtils::stringFormat("%s/%08x/%08x/user", path.c_str(), highID, lowID);
    FSError fserror;

    if (FSAMakeQuota(FSUtils::handle, FSUtils::newlibtoFSA(metaSavePath).c_str(), 0x666, 0x80000) != FS_ERROR_OK && FSUtils::checkEntry(metaSavePath.c_str()) != 2) {
        errorMessage.append("\n" + StringUtils::stringFormat(_("Error setting quota for %s"), metaSavePath.c_str()));
        errorCode += 4;
        goto error;
    }

    if (metaTitlePath.empty()) {
        errorMessage.append("\n" + (std::string) _("Neither the game nor its update is installed.\nStart the game once before using this title again."));
        errorCode += 8;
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

/// @brief Takes out of saveinfo.xml the profiles that have no folder any more, after a wipe or a move
/// @param folders the ones that have been deleted or moved, "common" or a profile. Empty for all
void removeFromSaveinfo(const Title *title, const std::vector<std::string> &folders) {
    static const std::string START = "<account", END = "</account>", ID = "persistentId=\"", INFO = "<info>", INFO_END = "</info>";

    const std::string savePath = StringUtils::stringFormat("%s/usr/save/%08x/%08x", title->isTitleOnUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:", title->highID, title->lowID);
    const std::string saveinfoPath = savePath + "/meta/saveinfo.xml";
    if (FSUtils::checkEntry(saveinfoPath.c_str()) != 1)
        return;

    std::stringstream content;
    content << std::ifstream(saveinfoPath).rdbuf();
    std::string text = content.str();

    bool changed = false;
    for (size_t start = 0; (start = text.find(START, start)) != std::string::npos;) {
        const size_t id = text.find(ID, start), end = text.find(END, start);
        if (end == std::string::npos || id > end)
            return;
        const std::string profile = text.substr(id + ID.size(), 8);
        const std::string folder = profile == "00000000" ? "common" : profile;
        if ((folders.empty() || std::ranges::find(folders, folder) != folders.end()) && FSUtils::checkEntry((savePath + "/user/" + folder).c_str()) == 0) {
            text.erase(start, end + END.size() - start);
            changed = true;
        } else
            start = end;
    }
    if (!changed)
        return;

    const size_t info = text.find(INFO), info_end = text.find(INFO_END);
    if (text.find(START) == std::string::npos && info < info_end && info_end != std::string::npos)
        text.replace(info, info_end + INFO_END.size() - info, "<info />");

    std::ofstream saveinfo(saveinfoPath);
    saveinfo << text;
    saveinfo.close();
    FSError fserror;
    if (saveinfo.fail() || !FSUtils::setOwnerAndMode(metaOwnerId, metaGroupId, (FSMode) 0x600, saveinfoPath, fserror))
        Console::showMessage(WARNING_CONFIRM, "%s\n\n%s", title->shortName, _("Warning - Error copying metadata saveinfo.xml. Not critical."));
}
