#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <malloc.h>
#include <mocha/mocha.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utils/ConsoleUtils.h>
#include <utils/EscapeFAT32Utils.h>
#include <utils/FSUtils.h>
#include <utils/InProgress.h>
#include <utils/LanguageUtils.h>
#include <utils/StatManager.h>
#include <utils/StringUtils.h>
#include <vector>


static file_buffer buffers[16];
static char *fileBuf[2];
static bool buffersInitialized = false;

static size_t written = 0;
static int readError;
static int writeError;

static bool confirmContinueOnCopyError(const std::string &msg);

bool FSUtils::initFS() {
    FSAInit();
    handle = FSAAddClient(nullptr);
    bool ret = Mocha_InitLibrary() == MOCHA_RESULT_SUCCESS;
    if (ret)
        ret = Mocha_UnlockFSClientEx(handle) == MOCHA_RESULT_SUCCESS;
    if (ret) {
        if (Mocha_MountFS("storage_slcc01", "/dev/slccmpt01", "/vol/storage_slcc01") == MOCHA_RESULT_ALREADY_EXISTS) // Avoid name clash with ftpiiu
            Mocha_MountFS("storage_slcc01", nullptr, "/vol/storage_slcc01");
        Mocha_MountFS("storage_mlc01", nullptr, "/vol/storage_mlc01");
        Mocha_MountFS("storage_usb01", nullptr, "/vol/storage_usb01");
        Mocha_MountFS("storage_usb02", nullptr, "/vol/storage_usb02");
        if (FSUtils::checkEntry("storage_usb01:/usr") == 2)
            usb = "storage_usb01:";
        else if (FSUtils::checkEntry("storage_usb02:/usr") == 2)
            usb = "storage_usb02:";
        return true;
    }
    return false;
}

void FSUtils::shutdownFS() {
    Mocha_UnmountFS("storage_slcc01");
    Mocha_UnmountFS("storage_mlc01");
    Mocha_UnmountFS("storage_usb01");
    Mocha_UnmountFS("storage_usb02");
    Mocha_DeInitLibrary();
    FSADelClient(handle);
    FSAShutdown();
}

void FSUtils::deinit_fs_buffers() {
    if (buffersInitialized) {
        for (auto &buffer : buffers) {
            if (buffer.buf != nullptr)
                free(buffer.buf);
        }
        for (auto &buffer : fileBuf) {
            if (buffer != nullptr)
                free(buffer);
        }
        buffersInitialized = false;
    }
}

std::string FSUtils::getUSB() {
    return usb;
}

std::string FSUtils::newlibtoFSA(std::string path) {
    if (path.rfind("storage_slcc01:", 0) == 0) {
        StringUtils::replace(path, "storage_slcc01:", "/vol/storage_slcc01");
    } else if (path.rfind("storage_mlc01:", 0) == 0) {
        StringUtils::replace(path, "storage_mlc01:", "/vol/storage_mlc01");
    } else if (path.rfind("storage_usb01:", 0) == 0) {
        StringUtils::replace(path, "storage_usb01:", "/vol/storage_usb01");
    } else if (path.rfind("storage_usb02:", 0) == 0) {
        StringUtils::replace(path, "storage_usb02:", "/vol/storage_usb02");
    }
    return path;
}

bool FSUtils::createFolder(const char *path) {
    std::string strPath(path);
    size_t pos = 0;
    std::string vol_prefix("fs:/vol/");
    if (strPath.starts_with(vol_prefix))
        pos = strPath.find('/', vol_prefix.length());
    std::string dir;
    while ((pos = strPath.find('/', pos + 1)) != std::string::npos) {
        dir = strPath.substr(0, pos);
        if (mkdir(dir.c_str(), 0666) != 0 && errno != EEXIST) {
            Console::showMessage(ERROR_CONFIRM, _("Error while creating folder:\n\n%s\n\n%s"), dir.c_str(), strerror(errno));
            return false;
        }
        FSAChangeMode(handle, FSUtils::newlibtoFSA(dir).c_str(), (FSMode) 0x666);
    }
    if (mkdir(strPath.c_str(), 0666) != 0 && errno != EEXIST) {
        Console::showMessage(ERROR_CONFIRM, _("Error while creating folder:\n\n%s\n\n%s"), dir.c_str(), strerror(errno));
        return false;
    }
    FSAChangeMode(handle, FSUtils::newlibtoFSA(strPath).c_str(), (FSMode) 0x666);
    return true;
}

bool FSUtils::removeDir(const std::string &pPath) {
    DIR *dir = opendir(pPath.c_str());
    if (dir == nullptr)
        return false;

    bool deleted = true;
    struct dirent *data;

    while ((data = readdir(dir)) != nullptr) {

        if (strcmp(data->d_name, "..") == 0 || strcmp(data->d_name, ".") == 0) continue;

        std::string tempPath = pPath + "/" + data->d_name;

        if (data->d_type & DT_DIR) {
            const std::string &origPath = tempPath;
            if (!removeDir(tempPath)) {
                deleted = false;
                if (InProgress::abortTask && InProgress::immediateAbort) {
                    closedir(dir);
                    return false;
                }
            }

            DrawUtils::beginDraw();
            DrawUtils::clear(COLOR_BLACK);
            showDeleteOperations(true, data->d_name, origPath);
            DrawUtils::endDraw();
            if (unlink(origPath.c_str()) == -1) {
                Console::showMessage(ERROR_CONFIRM, _("Failed to delete folder\n\n%s\n\n%s"), origPath.c_str(), strerror(errno));
                deleted = false;
            }
        } else {
            DrawUtils::beginDraw();
            DrawUtils::clear(COLOR_BLACK);
            showDeleteOperations(false, data->d_name, tempPath);
            DrawUtils::endDraw();
            if (unlink(tempPath.c_str()) == -1) {
                Console::showMessage(ERROR_CONFIRM, _("Failed to delete file\n\n%s\n\n%s"), tempPath.c_str(), strerror(errno));
                deleted = false;
            }
            if (InProgress::totalSteps > 1 || InProgress::immediateAbort == true) {
                InProgress::input->read();
                if (InProgress::input->get(ButtonState::HOLD, Button::L) && InProgress::input->get(ButtonState::HOLD, Button::MINUS)) {
                    InProgress::abortTask = true;
                    if (InProgress::immediateAbort) {
                        closedir(dir);
                        return false;
                    }
                }
            }
        }
    }

    if (closedir(dir) != 0) {
        Console::showMessage(ERROR_CONFIRM, _("Error while reading folder content\n\n%s\n\n%s"), pPath.c_str(), strerror(errno));
        return false;
    }
    return deleted;
}

bool FSUtils::createFolderUnlocked(const std::string &path) {
    std::string _path = FSUtils::newlibtoFSA(path);
    size_t pos = 0;
    std::string dir;
    while ((pos = _path.find('/', pos + 1)) != std::string::npos) {
        dir = _path.substr(0, pos);
        if ((dir == "/vol") || (dir == "/vol/storage_mlc01" || (dir == FSUtils::newlibtoFSA(getUSB()))))
            continue;
        FSError createdDirStatus = FSAMakeDir(handle, dir.c_str(), (FSMode) 0x666);
        if ((createdDirStatus != FS_ERROR_ALREADY_EXISTS) && (createdDirStatus != FS_ERROR_OK)) {
            Console::showMessage(ERROR_CONFIRM, _("Error while creating folder:\n\n%s\n\n%s"), dir.c_str(), FSAGetStatusStr(createdDirStatus));
            return false;
        }
    }
    FSError createdDirStatus = FSAMakeDir(handle, _path.c_str(), (FSMode) 0x666);
    if ((createdDirStatus != FS_ERROR_ALREADY_EXISTS) && (createdDirStatus != FS_ERROR_OK)) {
        Console::showMessage(ERROR_CONFIRM, _("Error while creating final folder:\n\n%s\n\n%s"), dir.c_str(), FSAGetStatusStr(createdDirStatus));
        return false;
    }
    return true;
}

void FSUtils::FSAMakeQuotaFromDir(const char *src_path, const char *dst_path, uint64_t accountSize, uint64_t commonSize) {
    uint64_t quotaSize;
    DIR *src_dir = opendir(src_path);
    if (src_dir == nullptr) // missing source is reported by the following copyDir
        return;
    struct dirent *entry;
    while ((entry = readdir(src_dir)) != nullptr) {
        if (entry->d_type == DT_DIR) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                continue;
            char sub_src_path[1024];
            snprintf(sub_src_path, sizeof(sub_src_path), "%s/%s", src_path, entry->d_name);
            char sub_dst_path[1024];
            snprintf(sub_dst_path, sizeof(sub_dst_path), "%s/%s", dst_path, entry->d_name);
            if (strncmp(entry->d_name, "common", 6) == 0)
                quotaSize = commonSize;
            else
                quotaSize = accountSize;
            FSAMakeQuota(handle, FSUtils::newlibtoFSA(sub_dst_path).c_str(), 0x666, quotaSize);
        }
    }
    closedir(src_dir);
}

void FSUtils::flushVol(const std::string &dstPath) {

    if (dstPath.rfind("storage_slcc01:", 0) == 0) {
        FSAFlushVolume(handle, "/vol/storage_slcc01");
    } else if (dstPath.rfind("storage_mlc01:", 0) == 0) {
        FSAFlushVolume(handle, "/vol/storage_mlc01");
    } else if (dstPath.rfind("storage_usb01:", 0) == 0) {
        FSAFlushVolume(handle, "/vol/storage_usb01");
    } else if (dstPath.rfind("storage_usb02:", 0) == 0) {
        FSAFlushVolume(handle, "/vol/storage_usb02");
    }
}

bool FSUtils::setOwnerAndMode(uint32_t owner, uint32_t group, FSMode mode, const std::string &path, FSError &fserror, bool show_errors /*= true*/) {

    const std::string fsaPath = FSUtils::newlibtoFSA(path);

    fserror = FSAChangeMode(handle, fsaPath.c_str(), mode);
    if (fserror != FS_ERROR_OK) {
        if (show_errors)
            Console::showMessage(ERROR_CONFIRM, _("Error\n%s\nsetting permissions for\n%s"), FSAGetStatusStr(fserror), path.c_str());
        return false;
    }

    fserror = FS_ERROR_OK;

    if (fsaPath.size() > FS_MAX_PATH) {
        if (show_errors)
            Console::showMessage(ERROR_SHOW, _("Path too long to set owner\n\n%s"), path.c_str());
        fserror = FS_ERROR_INVALID_PATH;
        return false;
    }

    FSAShimBuffer *shim = (FSAShimBuffer *) memalign(0x40, sizeof(FSAShimBuffer));
    if (!shim) {
        if (show_errors)
            Console::showMessage(ERROR_SHOW, _("Error creating shim for change perms\n\n%s"), path.c_str());
        return false;
    }

    shim->clientHandle = handle;
    shim->ipcReqType = FSA_IPC_REQUEST_IOCTL;
    strcpy(shim->request.changeOwner.path, fsaPath.c_str());
    shim->request.changeOwner.owner = owner;
    shim->request.changeOwner.group = group;
    shim->command = FSA_COMMAND_CHANGE_OWNER;
    fserror = __FSAShimSend(shim, 0);
    free(shim);

    if (fserror != FS_ERROR_OK) {
        if (show_errors)
            Console::showMessage(ERROR_CONFIRM, _("Error\n%s\nsetting owner %08x /group %08x for\n%s"), FSAGetStatusStr(fserror), owner, group, path.c_str());
        return false;
    }

    return true;
}

int FSUtils::checkEntry(const char *fPath) {
    struct stat st{};
    if (stat(fPath, &st) == -1)
        return 0; // path does not exist

    if (S_ISDIR(st.st_mode))
        return 2; // is a directory

    return 1; // is a file
}

/// @brief Deletes a file, or a folder and its content
/// @return true if there is nothing left in that path
bool FSUtils::removeEntry(const std::string &path) {
    int entryType = checkEntry(path.c_str());
    if (entryType == 2)
        removeDir(path);
    return entryType == 0 || unlink(path.c_str()) == 0;
}

/// @brief libmocha takes "\\" as another "/"
bool FSUtils::hasParentFolder(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    return (path + "/").find("/../") != std::string::npos;
}

bool FSUtils::readThread(FILE *srcFile, LockingQueue<file_buffer> *ready, LockingQueue<file_buffer> *done) {
    file_buffer currentBuffer{};
    ready->waitAndPop(currentBuffer);
    while ((currentBuffer.len = fread(currentBuffer.buf, 1, currentBuffer.buf_size, srcFile)) > 0) {
        done->push(currentBuffer);
        ready->waitAndPop(currentBuffer);
    }
    done->push(currentBuffer);
    if (ferror(srcFile) != 0) {
        readError = errno;
        return false;
    }
    return true;
}


bool FSUtils::writeThread(FILE *dstFile, LockingQueue<file_buffer> *ready, LockingQueue<file_buffer> *done, size_t /*totalSize*/) {
    uint bytes_written;
    file_buffer currentBuffer{};
    ready->waitAndPop(currentBuffer);
    written = 0;
    while (currentBuffer.len > 0 && (bytes_written = fwrite(currentBuffer.buf, 1, currentBuffer.len, dstFile)) == currentBuffer.len) {
        done->push(currentBuffer);
        ready->waitAndPop(currentBuffer);
        written += bytes_written;
    }
    done->push(currentBuffer);
    if (ferror(dstFile) != 0) {
        writeError = errno;
        return false;
    }
    return true;
}

bool FSUtils::copyFileThreaded(FILE *srcFile, FILE *dstFile, size_t totalSize, const std::string &pPath, const std::string &oPath) {
    LockingQueue<file_buffer> read;
    LockingQueue<file_buffer> write;
    if (!buffersInitialized) {
        bool allocOk = true;
        for (auto &buffer : buffers) {
            buffer.buf = aligned_alloc(0x40, IO_MAX_FILE_BUFFER);
            buffer.len = 0;
            buffer.buf_size = IO_MAX_FILE_BUFFER;
            if (buffer.buf == nullptr)
                allocOk = false;
        }
        fileBuf[0] = static_cast<char *>(aligned_alloc(0x40, IO_MAX_FILE_BUFFER));
        fileBuf[1] = static_cast<char *>(aligned_alloc(0x40, IO_MAX_FILE_BUFFER));
        if (fileBuf[0] == nullptr || fileBuf[1] == nullptr)
            allocOk = false;

        if (!allocOk) {
            for (auto &buffer : buffers) {
                free(buffer.buf);
                buffer.buf = nullptr;
            }
            free(fileBuf[0]);
            free(fileBuf[1]);
            fileBuf[0] = fileBuf[1] = nullptr;
            Console::showMessage(ERROR_CONFIRM, _("Cannot allocate copy buffers"));
            return false;
        }
        buffersInitialized = true;
    }

    for (auto &buffer : buffers)
        read.push(buffer);

    setvbuf(srcFile, fileBuf[0], _IOFBF, IO_MAX_FILE_BUFFER);
    setvbuf(dstFile, fileBuf[1], _IOFBF, IO_MAX_FILE_BUFFER);

    std::future<bool> readFut = std::async(std::launch::async, readThread, srcFile, &read, &write);
    std::future<bool> writeFut = std::async(std::launch::async, writeThread, dstFile, &write, &read, totalSize);
    uint32_t passedMs = 1;
    uint64_t startTime = OSGetTime();
    do {
        passedMs = (uint32_t) OSTicksToMilliseconds(OSGetTime() - startTime);
        if (passedMs == 0)
            passedMs = 1; // avoid 0 div
        DrawUtils::beginDraw();
        DrawUtils::clear(COLOR_BLACK);
        showFileOperation(basename(pPath.c_str()), pPath, oPath);
        Console::consolePrintPos(-2, 17, "Bytes Copied: %d of %d (%i kB/s)", written, totalSize, (uint32_t) (((uint64_t) written * 1000) / ((uint64_t) 1024 * passedMs)));
        DrawUtils::endDraw();
    } while (std::future_status::ready != writeFut.wait_for(std::chrono::milliseconds(0)));
    bool success = readFut.get() && writeFut.get();
    return success;
}


/// @brief Files that the console may need to start, such as the Mii databases and the accounts
static bool isSystemFile(const std::string &path) {
    for (const char *folder : {"/shared2/", "/usr/save/system/", "/usr/save/00050010/", "/usr/save/00050030/"})
        if (path.find(folder) != std::string::npos)
            return true;
    return false;
}

bool FSUtils::copyFile(const std::string &sPath, const std::string &initial_tPath, bool if_generate_FAT32_translation_file /*= false*/, bool enable_stat_manager /*=false*/) {

    std::string tPath(initial_tPath);
    if (sPath.find("savemiiMeta.json") != std::string::npos)
        return true;
    if (sPath.find("savemii_saveinfo.xml") != std::string::npos && tPath.find("/meta/saveinfo.xml") == std::string::npos)
        return true;
    if (sPath.find(FAT32EscapeFileManager::fat32_rename_file) != std::string::npos)
        return true;
    if (sPath.find("savemii_cfg_") != std::string::npos)
        return true;
    FILE *source = fopen(sPath.c_str(), "rb");
    if (source == nullptr) {
        Console::showMessage(ERROR_CONFIRM, _("Cannot open file for read\n\n%s\n\n%s"), sPath.c_str(), strerror(errno));
        return false;
    }

    FILE *dest = fopen(tPath.c_str(), "wb");
    if (dest == nullptr) {
        if ((errno == EINVAL || errno == ENAMETOOLONG || errno == ENOENT) && if_generate_FAT32_translation_file) {
            std::string escaped_spath{};
            std::string escaped_tpath{};
            std::string only_bp_escaped_spath{};
            if (Escape::constructEscapedSourceAndTargetPaths(sPath, initial_tPath, escaped_spath, escaped_tpath, only_bp_escaped_spath)) {
                dest = fopen(escaped_tpath.c_str(), "wb");
                if (dest != nullptr) {
                    tPath = escaped_tpath;
                    if (FAT32EscapeFileManager::active_fat32_escape_file_manager->append(escaped_spath, only_bp_escaped_spath, IS_FILE))
                        goto copy_file;
                    // something has gone wrong updating translation file
                    fclose(dest);
                    fclose(source);
                    return false;
                } else {
                    fclose(source);
                    Console::showMessage(ERROR_CONFIRM, _("Cannot open file for write\n\n%s\n\n%s"), escaped_tpath.c_str(), strerror(errno));
                    return false;
                }
            }
        }
        fclose(source);
        Console::showMessage(ERROR_CONFIRM, _("Cannot open file for write\n\n%s\n\n%s"), tPath.c_str(), strerror(errno));
        return false;
    }

copy_file:

    // in vWii, a file only accepts another owner while it is empty
    const bool isOwnerSetFirst = enable_stat_manager && StatManager::enable_set_stat && !StatManager::use_legacy_stat_cfg && tPath.starts_with("storage_slcc01:");
    if (isOwnerSetFirst) {
        fclose(dest);
        StatManager::apply_default_stat(tPath);
        dest = fopen(tPath.c_str(), "wb");
        if (dest == nullptr) {
            Console::showMessage(ERROR_CONFIRM, _("Cannot open file for write\n\n%s\n\n%s"), tPath.c_str(), strerror(errno));
            fclose(source);
            return false;
        }
    }

    size_t sizef = getFilesize(source);

    readError = 0;
    writeError = 0;
    bool success = copyFileThreaded(source, dest, sizef, sPath, tPath);

    fclose(source);

    std::string writeErrorStr{};

    if (writeError > 0)
        writeErrorStr.assign(strerror(writeError));

    if (fclose(dest) != 0) {
        success = false;
        if (writeError != 0)
            writeErrorStr.append("\n" + std::string(strerror(errno)));
        else {
            writeError = errno;
            writeErrorStr.assign(strerror(errno));
        }
        if (errno == 28) { // let's warn about the "no space left of device" that is generated when copy common savedata without wiping
            if (tPath.starts_with("storage"))
                writeErrorStr.append(_("\n\nbeware: if you haven't done it, try to wipe savedata before restoring"));
        }
    }

    if (!success) {
        if (!isSystemFile(tPath))
            unlink(tPath.c_str());
        if (readError > 0) {
            Console::showMessage(ERROR_CONFIRM, _("Read error\n\n%s\n\n reading from %s"), strerror(readError), sPath.c_str());
        }
        if (writeError > 0) {
            Console::showMessage(ERROR_CONFIRM, _("Write error\n\n%s\n\n copying to %s"), writeErrorStr.c_str(), sPath.c_str());
        }
        return false;
    }

    if (enable_stat_manager) {
        // backup
        if (StatManager::enable_get_stat) {
            if (!StatManager::get_stat(sPath)) {
                Console::showMessage(ERROR_CONFIRM, _("Error creating permission file - Backup/Restore is not reliable"));
                return false;
            }
        }

        // restore
        if (StatManager::enable_set_stat && !isOwnerSetFirst)
            StatManager::apply_default_stat(tPath);

        // copy to other profile/device
        if (StatManager::enable_copy_stat)
            StatManager::copy_stat(sPath, tPath);
    } else {
        FSAChangeMode(handle, FSUtils::newlibtoFSA(tPath).c_str(), (FSMode) 0x666);
    }

    return true;
}

#ifndef MOCK
bool FSUtils::copyDir(const std::string &sPath, const std::string &initial_tPath, bool if_generate_FAT32_translation_file /*= false*/, bool enable_stat_manager /*=false*/) { // Source: ft2sd

    std::string tPath(initial_tPath);
    DIR *dir = opendir(sPath.c_str());
    if (dir == nullptr) {
        InProgress::copyErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error opening source dir\n\n%s\n\n%s"), sPath.c_str(), strerror(errno));
        return false;
    }

    if ((mkdir(tPath.c_str(), 0666) != 0) && errno != EEXIST) {
        if ((errno == EINVAL || errno == ENAMETOOLONG || errno == ENOENT) && if_generate_FAT32_translation_file) {
            std::string escaped_spath{};
            std::string escaped_tpath{};
            std::string only_bp_escaped_spath{};
            if (Escape::constructEscapedSourceAndTargetPaths(sPath, initial_tPath, escaped_spath, escaped_tpath, only_bp_escaped_spath)) {
                if ((mkdir(escaped_tpath.c_str(), 0666) != 0) && errno != EEXIST) {
                    goto mkdir_error;
                }
                tPath = escaped_tpath;
                if (FAT32EscapeFileManager::active_fat32_escape_file_manager->append(escaped_spath, only_bp_escaped_spath, IS_DIR))
                    goto dir_created;

                // something has gone wrong wrting the translation file
                InProgress::copyErrorsCounter++;
                closedir(dir);
                return false;
            }
        }
    mkdir_error:
        InProgress::copyErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error creating folder\n\n%s\n\n%s"), tPath.c_str(), strerror(errno));
        closedir(dir);
        return false;
    }

dir_created:

    if (enable_stat_manager) {
        // restore
        if (StatManager::enable_set_stat)
            StatManager::apply_default_stat(tPath);

        // backup
        if (StatManager::enable_get_stat) {
            if (!StatManager::get_stat(sPath)) {
                InProgress::copyErrorsCounter++;
                std::string errorMessage = StringUtils::stringFormat(_("Error creating permission file - Backup/Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), InProgress::copyErrorsCounter);
                if (!confirmContinueOnCopyError(errorMessage)) {
                    closedir(dir);
                    return false;
                }
            }
        }


        // copy to other profile/device
        if (StatManager::enable_copy_stat)
            StatManager::copy_stat(sPath, tPath);
    }

    struct dirent *data;

    errno = 0;
    while ((data = readdir(dir)) != nullptr) {

        if (strcmp(data->d_name, "..") == 0 || strcmp(data->d_name, ".") == 0)
            continue;

        std::string targetPath = StringUtils::stringFormat("%s/%s", tPath.c_str(), data->d_name);

        if ((data->d_type & DT_DIR) != 0) {
            if (!copyDir(sPath + StringUtils::stringFormat("/%s", data->d_name), targetPath, if_generate_FAT32_translation_file, enable_stat_manager)) {
                std::string errorMessage = StringUtils::stringFormat(_("Error copying directory - Backup/Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), InProgress::copyErrorsCounter);
                if (!confirmContinueOnCopyError(errorMessage)) {
                    closedir(dir);
                    return false;
                }
            }
        } else {
            if (!copyFile(sPath + StringUtils::stringFormat("/%s", data->d_name), targetPath, if_generate_FAT32_translation_file, enable_stat_manager)) {
                InProgress::copyErrorsCounter++;
                std::string errorMessage = StringUtils::stringFormat(_("Error copying file - Backup/Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), InProgress::copyErrorsCounter);
                if (!confirmContinueOnCopyError(errorMessage)) {
                    closedir(dir);
                    return false;
                }
            }
        }
        errno = 0;
        if (InProgress::totalSteps > 1 || InProgress::immediateAbort) {
            InProgress::input->read();
            if (InProgress::input->get(ButtonState::HOLD, Button::L) && InProgress::input->get(ButtonState::HOLD, Button::MINUS)) {
                InProgress::abortTask = true;
                if (InProgress::immediateAbort) {
                    closedir(dir);
                    return false;
                }
            }
        }
    }

    if (errno != 0) {
        InProgress::copyErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error while parsing folder content\n\n%s\n\n%s\n\nCopy may be incomplete"), sPath.c_str(), strerror(errno));
        std::string errorMessage = StringUtils::stringFormat(_("Error copying directory - Backup/Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), InProgress::copyErrorsCounter);
        if (!confirmContinueOnCopyError(errorMessage)) {
            closedir(dir);
            return false;
        }
    }

    if (closedir(dir) != 0) {
        InProgress::copyErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error while closing folder\n\n%s\n\n%s"), sPath.c_str(), strerror(errno));
        std::string errorMessage = StringUtils::stringFormat(_("Error copying directory - Backup/Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), InProgress::copyErrorsCounter);
        if (!confirmContinueOnCopyError(errorMessage)) {
            return false;
        }
    }

    return (InProgress::copyErrorsCounter == 0);
}
#else
static bool copyDir(const std::string &sPath, const std::string &tPath) {
    WHBLogPrintf("copy %s %s --> %s(%d)", sPath.c_str(), tPath.c_str(), f_copyDir > 0 ? "KO" : "OK", f_copyDir);
    if (f_copyDir-- > 0)
        return false;
    else
        return true;
}
#endif

void FSUtils::showFileOperation(const std::string &file_name, const std::string &file_src, const std::string &file_dest) {
    DrawUtils::setFontColor(COLOR_INFO);
    Console::consolePrintPos(-2, 0, ">> %s", InProgress::titleName.c_str());
    Console::consolePrintPosAligned(0, 4, 2, "%d/%d", InProgress::currentStep, InProgress::totalSteps);
    DrawUtils::setFontColor(COLOR_TEXT);
    Console::consolePrintPos(-2, 1, _("Copying file: %s"), file_name.c_str());
    Console::consolePrintPosMultiline(-2, 3, _("From: %s"), file_src.c_str());
    Console::consolePrintPosMultiline(-2, 10, _("To: %s"), file_dest.c_str());
    if (InProgress::totalSteps > 1 || InProgress::immediateAbort) {
        if (InProgress::abortTask) {
            DrawUtils::setFontColor(COLOR_LIST_DANGER);
            Console::consolePrintPosAligned(17, 4, 2, _("Will abort..."));
        } else {
            DrawUtils::setFontColor(COLOR_INFO);
            Console::consolePrintPosAligned(17, 4, 2, _("Abort:\\ue083+\\ue046"));
        }
    }
    DrawUtils::setFontColor(COLOR_TEXT);
}

void FSUtils::showDeleteOperations(bool isFolder, const char *name, const std::string &path) {
    DrawUtils::setFontColor(COLOR_INFO);
    Console::consolePrintPos(-2, 0, ">> %s", InProgress::titleName.c_str());
    Console::consolePrintPosAligned(0, 4, 2, "%d/%d", InProgress::currentStep, InProgress::totalSteps);
    DrawUtils::setFontColor(COLOR_TEXT);
    Console::consolePrintPos(-2, 1, isFolder ? _("Deleting folder %s") : _("Deleting file %s"), name);
    Console::consolePrintPosMultiline(-2, 3, _("From: \n%s"), path.c_str());
    if (InProgress::totalSteps > 1 || InProgress::immediateAbort) {
        if (InProgress::abortTask) {
            DrawUtils::setFontColor(COLOR_LIST_DANGER);
            Console::consolePrintPosAligned(17, 4, 2, _("Will abort..."));
        } else {
            DrawUtils::setFontColor(COLOR_INFO);
            Console::consolePrintPosAligned(17, 4, 2, _("Abort:\\ue083+\\ue046"));
        }
    }
    DrawUtils::setFontColor(COLOR_TEXT);
}

/// @brief Loads the whole file. The buffer has a final zero after it, not counted in the size, so that it can be read as a text
int32_t FSUtils::loadFile(const char *fPath, uint8_t **buf) {
    int32_t ret = -23;
    *buf = nullptr;
    FILE *file = fopen(fPath, "rb");
    if (file != nullptr) {
        struct stat st{};
        if (stat(fPath, &st) == 0 && st.st_size > 0) {
            size_t size = (size_t) st.st_size;
            uint8_t *data = (uint8_t *) malloc(size + 1);
            if (data != nullptr) {
                data[size] = 0;
                if (fread(data, size, 1, file) == 1) {
                    *buf = data;
                    ret = (int32_t) size;
                } else {
                    free(data);
                }
            }
        }
        fclose(file);
    }
    return ret;
}

int32_t FSUtils::loadFilePart(const char *fPath, uint32_t start, uint32_t size, uint8_t **buf) {
    int32_t ret = -23;
    *buf = nullptr;
    FILE *file = fopen(fPath, "rb");
    if (file != nullptr) {
        struct stat st{};
        if (stat(fPath, &st) != 0 || st.st_size < 0 || ((uint64_t) start + size) > (uint64_t) st.st_size) {
            fclose(file);
            return -43;
        }
        if (fseek(file, start, SEEK_SET) == -1) {
            fclose(file);
            return -43;
        }

        uint8_t *data = (uint8_t *) malloc(size);
        if (data != nullptr) {
            if (fread(data, size, 1, file) == 1) {
                *buf = data;
                ret = (int32_t) size;
            } else {
                free(data);
            }
        }
        fclose(file);
    }
    return ret;
}


bool FSUtils::folderEmpty(const char *fPath) {
    DIR *dir = opendir(fPath);
    if (dir == nullptr)
        return true; // if empty or non-existant, return true.

    bool empty = true;
    struct dirent *data;
    while ((data = readdir(dir)) != nullptr) {
        // rewritten to work wether ./.. are returned or not
        if (strcmp(data->d_name, ".") == 0 || strcmp(data->d_name, "..") == 0)
            continue;
        empty = false;
        break;
    }

    closedir(dir);
    return empty;
}


bool FSUtils::folderEmptyIgnoreSavemii(const char *fPath) {
    DIR *dir = opendir(fPath);
    if (dir == nullptr)
        return true; // if empty or non-existant, return true.

    bool empty = true;
    struct dirent *data;
    while ((data = readdir(dir)) != nullptr) {
        // rewritten to work wether ./.. are returned or not
        if (strcmp(data->d_name, ".") == 0 || strcmp(data->d_name, "..") == 0 || strcmp(data->d_name, "savemiiMeta.json") == 0)
            continue;
        empty = false;
        break;
    }

    closedir(dir);
    return empty;
}

/// @brief The files that savemii adds to a backup, which copyFile does not copy to the savedata
bool FSUtils::isSavemiiFile(const std::string &name) {
    return name == "savemiiMeta.json" || name == "savemii_saveinfo.xml" || name.starts_with("savemii_cfg_") || "/" + name == FAT32EscapeFileManager::fat32_rename_file;
}

/// @brief Looks also in the subfolders. Neither empty folders nor the files that savemii adds to a backup are savedata
/// @param path
/// @return true if there is at least one file of savedata
bool FSUtils::hasSavedataFiles(const std::string &path) {
    DIR *dir = opendir(path.c_str());
    if (dir == nullptr)
        return false;

    bool found = false;
    struct dirent *data;
    while (!found && (data = readdir(dir)) != nullptr) {
        const std::string name = data->d_name;
        if (name == "." || name == "..")
            continue;
        if (data->d_type & DT_DIR)
            found = hasSavedataFiles(path + "/" + name);
        else
            found = !isSavemiiFile(name);
    }

    closedir(dir);
    return found;
}

/// @brief Recusrsively set mode and owner using FSA functions. Reuses InProgress::copyErrorsCounter, so it must be zeroed before entering the function.
/// @param owner
/// @param group
/// @param mode
/// @param path
/// @param fserror
/// @return
bool FSUtils::setOwnerAndModeRec(uint32_t owner, uint32_t group, FSMode mode, const std::string &path, FSError &fserror) {

    setOwnerAndMode(owner, group, mode, path, fserror);

    DIR *dir = opendir(path.c_str());
    if (dir == nullptr) {
        InProgress::copyErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error opening source dir\n\n%s\n\n%s"), path.c_str(), strerror(errno));
        return false;
    }

    struct dirent *data;

    errno = 0;
    while ((data = readdir(dir)) != nullptr) {

        if (strcmp(data->d_name, "..") == 0 || strcmp(data->d_name, ".") == 0)
            continue;
        std::string tPath = path + StringUtils::stringFormat("/%s", data->d_name);

        if ((data->d_type & DT_DIR) != 0) {
            if (!setOwnerAndModeRec(owner, group, mode, tPath, fserror)) {
                std::string errorMessage = StringUtils::stringFormat(_("Error setting permissions - Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), InProgress::copyErrorsCounter);
                if (!confirmContinueOnCopyError(errorMessage)) {
                    closedir(dir);
                    return false;
                }
            }
        } else {
            if (!setOwnerAndMode(owner, group, mode, tPath, fserror)) {
                InProgress::copyErrorsCounter++;
                std::string errorMessage = StringUtils::stringFormat(_("Error setting permissions - Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), InProgress::copyErrorsCounter);
                if (!confirmContinueOnCopyError(errorMessage)) {
                    closedir(dir);
                    return false;
                }
            }
        }
        errno = 0;
        if (InProgress::totalSteps > 1) {
            InProgress::input->read();
            if (InProgress::input->get(ButtonState::HOLD, Button::L) && InProgress::input->get(ButtonState::HOLD, Button::MINUS)) {
                InProgress::abortTask = true;
            }
        }
    }

    if (errno != 0) {
        InProgress::copyErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error while parsing folder content\n\n%s\n\n%s\n\nCopy may be incomplete"), path.c_str(), strerror(errno));
        std::string errorMessage = StringUtils::stringFormat(_("Error setting permissions - Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), InProgress::copyErrorsCounter);
        if (!confirmContinueOnCopyError(errorMessage)) {
            closedir(dir);
            return false;
        }
    }

    if (closedir(dir) != 0) {
        InProgress::copyErrorsCounter++;
        Console::showMessage(ERROR_CONFIRM, _("Error while closing folder\n\n%s\n\n%s"), path.c_str(), strerror(errno));
        std::string errorMessage = StringUtils::stringFormat(_("Error setting permissions - Restore is not reliable\nErrors so far: %d\nDo you want to continue?"), InProgress::copyErrorsCounter);
        if (!confirmContinueOnCopyError(errorMessage)) {
            return false;
        }
    }

    return (InProgress::copyErrorsCounter == 0);
}

int32_t FSUtils::loadFile(const char *fPath, std::vector<uint8_t> &buf) {
    buf.clear();

    FILE *file = fopen(fPath, "rb");
    if (file == nullptr) return -23;

    struct stat st{};
    if (stat(fPath, &st) != 0 || st.st_size <= 0) {
        fclose(file);
        return -23; // invalid or empty
    }

    size_t size = (size_t) st.st_size;

    try {
        buf.resize(size);
    } catch (const std::bad_alloc &) {
        fclose(file);
        return -50; // OOM
    }

    if (fread(buf.data(), size, 1, file) != 1) {
        buf.clear();
        fclose(file);
        return -23;
    }

    fclose(file);
    return (int32_t) size;
}

int32_t FSUtils::loadFilePart(const char *fPath, uint32_t start, uint32_t size, std::vector<uint8_t> &buf) {
    buf.clear();

    FILE *file = fopen(fPath, "rb");
    if (file == nullptr) return -23;

    struct stat st{};
    if (stat(fPath, &st) != 0 || st.st_size < 0 || ((uint64_t) start + size) > (uint64_t) st.st_size) {
        fclose(file);
        return -43;
    }

    if (fseek(file, start, SEEK_SET) == -1) {
        fclose(file);
        return -43;
    }

    try {
        buf.resize(size);
    } catch (const std::bad_alloc &) {
        fclose(file);
        return -50;
    }

    if (fread(buf.data(), size, 1, file) != 1) {
        buf.clear();
        fclose(file);
        return -23;
    }

    fclose(file);
    return (int32_t) size;
}

/// @brief rename that for vWii storage does copy&delete because rename does not work (returns IO ERROR)
/// @param src_path
/// @param dst_path
/// @return
int FSUtils::slc_resilient_rename(std::string &src_path, std::string &dst_path) {
    int res;

    if (src_path.rfind("storage_slcc01:", 0) == 0) {
        res = FSUtils::copyFile(src_path.c_str(), dst_path.c_str()) ? 0 : 1;
        if (res == 0)
            unlink(src_path.c_str());
    } else {
        res = rename(src_path.c_str(), dst_path.c_str());
    }

    return res;
}

/**
 * @brief Prompt "do you want to continue?" at most once per NEW copy error. 
 *  - if the user already chose to abort deeper in the recursion, propagate the abort without prompting
 * - if no error is newer than the last one the user was asked about, the error was already handled
 *   below (message/prompt already shown) so continue silently instead of re-prompting at each level
 * @param msg 
 * @return true to continue
 * @return false to abort
 */
static bool confirmContinueOnCopyError(const std::string &msg) {
    if (InProgress::promptedErrorsCounter > InProgress::copyErrorsCounter)
        InProgress::promptedErrorsCounter = 0; // copyErrorsCounter was reset by a new operation, drop stale ack
    if (InProgress::abortCopy)
        return false;
    if (InProgress::copyErrorsCounter <= InProgress::promptedErrorsCounter)
        return true; // already acknowledged deeper down
    if (!Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), msg.c_str())) {
        InProgress::abortCopy = true;
        return false;
    }
    InProgress::promptedErrorsCounter = InProgress::copyErrorsCounter;
    return true;
}