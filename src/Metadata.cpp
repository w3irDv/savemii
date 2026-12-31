#include <Metadata.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <utils/ConsoleUtils.h>
#include <utils/FSUtils.h>
#include <utils/LanguageUtils.h>

#define FS_ALIGN(x) ((x + 0x3F) & ~(0x3F))

bool Metadata::read() {
    if (FSUtils::checkEntry(this->path.c_str()) != 0) {
        FILE *f = fopen(this->path.c_str(), "rb");
        if (f == nullptr)
            return false;
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len < 0) {
            fclose(f);
            return false;
        }

        char *data = (char *) aligned_alloc(0x40, FS_ALIGN(len + 1));
        if (data == nullptr) {
            fclose(f);
            return false;
        }

        if (fread(data, 1, len, f) != (size_t) len) {
            free(data);
            fclose(f);
            return false;
        }
        data[len] = '\0';
        fclose(f);

        json_error_t error;
        json_t *root = json_loads(data, 0, &error);

        if (root) {
            std::string metadata{};
            const char *Date = json_string_value(json_object_get(root, "Date"));
            if (Date != nullptr) {
                this->Date.assign(Date);
            }
            const char *storage = json_string_value(json_object_get(root, "storage"));
            if (storage != nullptr) {
                this->storage.assign(storage);
            }
            const char *serialId = json_string_value(json_object_get(root, "serialId"));
            if (serialId != nullptr) {
                this->serialId.assign(serialId);
            }
            const char *tag = json_string_value(json_object_get(root, "tag"));
            if (tag != nullptr) {
                this->tag.assign(tag);
            }
            char hexID[9];
            const char *hID = json_string_value(json_object_get(root, "highID"));
            if (hID != nullptr) {
                snprintf(hexID, 9, "%s", hID);
                this->highID = static_cast<uint32_t>(strtoul(hexID, nullptr, 16));
            }
            const char *lID = json_string_value(json_object_get(root, "lowID"));
            if (lID != nullptr) {
                snprintf(hexID, 9, "%s", lID);
                this->lowID = static_cast<uint32_t>(strtoul(hexID, nullptr, 16));
            }
            const char *vWHID = json_string_value(json_object_get(root, "vWiiHighID"));
            if (vWHID != nullptr) {
                snprintf(hexID, 9, "%s", vWHID);
                this->vWiiHighID = static_cast<uint32_t>(strtoul(hexID, nullptr, 16));
            }
            const char *vWLID = json_string_value(json_object_get(root, "vWiiLowID"));
            if (vWLID != nullptr) {
                snprintf(hexID, 9, "%s", vWLID);
                this->vWiiLowID = static_cast<uint32_t>(strtoul(hexID, nullptr, 16));
            }
            const char *sName = json_string_value(json_object_get(root, "shortName"));
            if (sName != nullptr) {
                strlcpy(this->shortName, sName, 256);
            }
            const char *backup_format_char = json_string_value(json_object_get(root, "backupFormat"));
            if (backup_format_char != nullptr) {
                this->backupFormat.assign(backup_format_char);
            }
            const char *backupHealth = json_string_value(json_object_get(root, "backupHealth"));
            if (backupHealth != nullptr) {
                try { 
                    this->backupHealth = std::stoi(backupHealth,nullptr,10);
                }
                catch (...) {
                    this->backupHealth = 0 ; // legacy behaviour, backups are assumed to be ok ...
                }
            }
            json_decref(root);
            free(data);
            return true;
        }
        free(data);
    }
    return false;
}

bool Metadata::isIncomplete() const {
    return backupHealth != BACKUP_OK || tag == _("BACKUP IN PROGRESS");
}

std::string Metadata::get() {
    if (read()) {
        std::string metadataMessage{};
        metadataMessage.assign(this->Date);
        if (this->storage != "")
            metadataMessage.append(_(", from ")).append(this->storage);
        metadataMessage.append(" | ").append(this->serialId);
        return metadataMessage;
    }
    return "";
}

std::string Metadata::simpleFormat() {
    if (this->Date != "") {
        std::string metadataMessage{};
        metadataMessage.assign(this->Date);
        if (this->storage != "")
            metadataMessage.append(_(", from ")).append(this->storage);
        metadataMessage.append(" | ").append(this->serialId);
        return metadataMessage;
    }
    return "";
}

bool Metadata::set(const std::string &date, bool isUSB) {

    this->Date = date;
    this->storage = isUSB ? "USB" : "NAND";
    this->serialId = AmbientConfig::thisConsoleSerialId;

    return write();
}

bool Metadata::set(const std::string &date, const std::string &source) {

    this->Date = date;
    this->storage = source.c_str();
    this->serialId = AmbientConfig::thisConsoleSerialId;

    return write();
}

/// @brief Writes the file with the date and the tag, and frees config
static bool write_config(json_t *config, const std::string &path, bool show_errors) {
    char *configString = json_dumps(config, JSON_INDENT(2));
    json_decref(config);

    FILE *fp = configString == nullptr ? nullptr : fopen(path.c_str(), "wb");
    bool written = fp != nullptr && fwrite(configString, strlen(configString), 1, fp) == 1;
    int error = errno;
    if (fp != nullptr && fclose(fp) != 0 && written) {
        error = errno;
        written = false;
    }
    free(configString);

    if (!written && show_errors)
        Console::showMessage(ERROR_CONFIRM, _("The date and the tag of this backup could not be saved\n\n%s\n\n%s"), path.c_str(), strerror(error));
    return written;
}

bool Metadata::write(bool show_errors /*= true*/) {
    json_t *config = json_object();
    if (config == nullptr)
        return false;

    json_object_set_new(config, "Date", json_string(this->Date.c_str()));
    json_object_set_new(config, "serialId", json_string(this->serialId.c_str()));
    json_object_set_new(config, "storage", json_string(this->storage.c_str()));
    json_object_set_new(config, "tag", json_string(this->tag.c_str()));
    char hID[9];
    char lID[9];
    snprintf(hID, 9, "%08x", highID);
    snprintf(lID, 9, "%08x", lowID);
    json_object_set_new(config, "highID", json_string(hID));
    json_object_set_new(config, "lowID", json_string(lID));
    snprintf(hID, 9, "%08x", vWiiHighID);
    snprintf(lID, 9, "%08x", vWiiLowID);
    json_object_set_new(config, "vWiiHighID", json_string(hID));
    json_object_set_new(config, "vWiiLowID", json_string(lID));
    json_object_set_new(config, "shortName", json_string(this->shortName));
    json_object_set_new(config, "backupFormat", json_string(this->backupFormat.c_str()));
    json_object_set_new(config, "backupHealth", json_string(std::to_string(this->backupHealth).c_str()));

    return write_config(config, this->path, show_errors);
}


bool Metadata::write_mii() {
    json_t *config = json_object();
    if (config == nullptr)
        return false;

    json_object_set_new(config, "Date", json_string(this->Date.c_str()));
    json_object_set_new(config, "serialId", json_string(this->serialId.c_str()));
    json_object_set_new(config, "storage", json_string(this->storage.c_str()));
    json_object_set_new(config, "tag", json_string(this->tag.c_str()));
    if (!this->repo_name.empty())
        json_object_set_new(config, "repoName", json_string(this->repo_name.c_str()));
    json_object_set_new(config, "backupHealth", json_string(std::to_string(this->backupHealth).c_str()));

    return write_config(config, this->path, true);
}


bool Metadata::read_mii() {
    this->repo_name.clear();
    if (FSUtils::checkEntry(this->path.c_str()) != 0) {
        FILE *f = fopen(this->path.c_str(), "rb");
        if (f == nullptr)
            return false;
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len < 0) {
            fclose(f);
            return false;
        }

        char *data = (char *) aligned_alloc(0x40, FS_ALIGN(len + 1));
        if (data == nullptr) {
            fclose(f);
            return false;
        }

        if (fread(data, 1, len, f) != (size_t) len) {
            free(data);
            fclose(f);
            return false;
        }
        data[len] = '\0';
        fclose(f);

        json_error_t error;
        json_t *root = json_loads(data, 0, &error);

        if (root) {
            std::string metadata{};
            const char *Date = json_string_value(json_object_get(root, "Date"));
            if (Date != nullptr) {
                this->Date.assign(Date);
            }
            const char *storage = json_string_value(json_object_get(root, "storage"));
            if (storage != nullptr) {
                this->storage.assign(storage);
            }
            const char *serialId = json_string_value(json_object_get(root, "serialId"));
            if (serialId != nullptr) {
                this->serialId.assign(serialId);
            }
            const char *tag = json_string_value(json_object_get(root, "tag"));
            if (tag != nullptr) {
                this->tag.assign(tag);
            }
            const char *repo_name = json_string_value(json_object_get(root, "repoName"));
            if (repo_name != nullptr) {
                this->repo_name.assign(repo_name);
            }
            const char *backupHealth = json_string_value(json_object_get(root, "backupHealth"));
            if (backupHealth != nullptr) {
                try { 
                    this->backupHealth = std::stoi(backupHealth,nullptr,10);
                }
                catch (...) {
                    this->backupHealth = 0 ; // legacy behaviour, backups are assumed to be ok ...
                }
            }
            json_decref(root);
            free(data);
            return true;
        }
        free(data);
    }
    return false;
}