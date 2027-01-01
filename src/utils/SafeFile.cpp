#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#include <utils/ConsoleUtils.h>
#include <utils/FSUtils.h>
#include <utils/LanguageUtils.h>
#include <utils/SafeFile.h>
#include <utils/SaveSpace.h>

using SafeFile::File;
typedef std::vector<uint8_t> Bytes;

static bool isVWii(const std::string &path) {
    return path.starts_with("storage_slcc01:");
}

static std::string folderOf(const std::string &path) {
    return path.substr(0, path.find_last_of('/'));
}

static bool writeContent(const std::string &path, const uint8_t *data, size_t size) {
    FILE *file = fopen(path.c_str(), "wb");
    if (file == nullptr) {
        Console::showMessage(ERROR_CONFIRM, _("Error opening file \n%s\n\n%s"), path.c_str(), strerror(errno));
        return false;
    }
    if (size > 0 && fwrite(data, 1, size, file) != size) {
        Console::showMessage(ERROR_CONFIRM, _("Error writing file\n\n%s\n\n%s"), path.c_str(), strerror(errno));
        fclose(file);
        return false;
    }
    if (fclose(file) != 0) {
        Console::showMessage(ERROR_CONFIRM, _("Error closing file \n%s\n\n%s"), path.c_str(), strerror(errno));
        return false;
    }
    FSUtils::flushVol(path);

    struct stat written {};
    if (stat(path.c_str(), &written) != 0 || (size_t) written.st_size != size) {
        Console::showMessage(ERROR_CONFIRM, _("Error writing file\n\n%s\n\n%s"), path.c_str(), strerror(EIO));
        return false;
    }
    return true;
}

static bool writeWithOwner(const File &file) {
    const auto setOwner = [&file]() {
        FSError fserror;
        return file.owner == 0 || FSUtils::setOwnerAndMode(file.owner, file.group, file.mode, file.path, fserror);
    };
    if (isVWii(file.path)) // there, a file only accepts another owner while it is empty
        return writeContent(file.path, nullptr, 0) && setOwner() && writeContent(file.path, file.data, file.size);
    return writeContent(file.path, file.data, file.size) && setOwner();
}

/// @brief In vWii, rename replaces the old file. In the other storages it has to be deleted just before
static bool moveOver(const std::string &from, const File &to, const Bytes &old) {
    const bool exists = !isVWii(to.path) && FSUtils::checkEntry(to.path.c_str()) == 1;
    if (exists && unlink(to.path.c_str()) != 0) {
        Console::showMessage(ERROR_CONFIRM, _("Error removing db file %s\n\n%s\n\n"), to.path.c_str(), strerror(errno));
        return false;
    }
    if (rename(from.c_str(), to.path.c_str()) == 0)
        return true;
    Console::showMessage(ERROR_CONFIRM, _("Error renaming file \n%s\n\n%s"), from.c_str(), strerror(errno));
    if (exists && !old.empty()) {
        unlink(from.c_str()); // it may need its space
        writeWithOwner({to.path, old.data(), old.size(), to.owner, to.group, to.mode});
    }
    return false;
}

static bool replace(File file, const Bytes &old) {
    const std::string workFolder = "storage_slcc01:/tmp/savemii";
    File newFile = file;
    if (isVWii(file.path)) { // a file cannot change its name there, but it can go to another folder
        FSAStat folder;
        if (FSAGetStat(FSUtils::handle, FSUtils::newlibtoFSA(folderOf(file.path)).c_str(), &folder) == FS_ERROR_OK) {
            file.owner = newFile.owner = folder.owner;
            file.group = newFile.group = folder.group;
        }
        if (!FSUtils::createFolderUnlocked(workFolder))
            return false;
        newFile.path = workFolder + file.path.substr(file.path.find_last_of('/'));
    } else {
        newFile.path = file.path + "t";
    }

    unlink(newFile.path.c_str());
    const bool done = writeWithOwner(newFile) && moveOver(newFile.path, file, old);
    if (!done)
        unlink(newFile.path.c_str());
    if (isVWii(file.path))
        rmdir(workFolder.c_str());
    FSUtils::flushVol(file.path);
    return done;
}

static bool hasContent(const std::string &path, const Bytes &content) {
    Bytes now;
    FSUtils::loadFile(path.c_str(), now);
    return now == content;
}

bool SafeFile::write(const std::vector<File> &files) {
    for (const File &file : files) {
        const std::string noSpace = SaveSpace::checkNewFile(file.path, file.size);
        if (!noSpace.empty()) {
            Console::showMessage(ERROR_CONFIRM, "%s\n\n%s", noSpace.c_str(), _("Nothing has been changed."));
            return false;
        }
    }

    std::vector<Bytes> old(files.size());
    std::vector<bool> existed;
    for (size_t i = 0; i < files.size(); i++) {
        existed.push_back(FSUtils::checkEntry(files[i].path.c_str()) == 1);
        FSUtils::loadFile(files[i].path.c_str(), old[i]);
    }

    size_t written = 0;
    while (written < files.size() && replace(files[written], old[written]))
        written++;
    if (written == files.size())
        return true;

    for (size_t i = 0; i < written; i++) {
        const File &file = files[i];
        if (!existed[i])
            unlink(file.path.c_str());
        else if (!old[i].empty())
            replace({file.path, old[i].data(), old[i].size(), file.owner, file.group, file.mode}, old[i]);
    }

    for (size_t i = 0; i < files.size(); i++) {
        if (hasContent(files[i].path, old[i]))
            continue;
        Console::showMessage(ERROR_CONFIRM, "%s\n\n%s", files[i].path.c_str(), _("Unrecoverable Error - Please restore db from a Backup"));
        return false;
    }
    Console::showMessage(ERROR_CONFIRM, "%s\n\n%s", files.front().path.c_str(), _("Nothing has been changed."));
    return false;
}
