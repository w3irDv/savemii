#pragma once

#include <string>
#include <unistd.h>
#include <utils/TitleUtils.h>
#include <vector>

namespace StatManager {

    bool apply_stat_file();
    bool open_stat_file_for_write(Title *title, int slot, const std::vector<std::string> &replaced_subpaths = {});
    bool open_stat_file_for_write(const std::string &path);
    bool open_stat_file_for_read(Title *title, int slot);
    bool close_stat_file_for_write();
    bool close_stat_file_for_read();
    bool stat_file_exists(Title *title, int slot);
    bool get_stat(const std::string &filepath);
    bool copy_stat(const std::string &source_file, const std::string &target_file);
    bool apply_default_stat(const std::string &filepath);
    bool apply_default_owner(const std::string &filepath, uint16_t fsmode);
    std::string get_error_message();
    void set_default_stat(uint32_t uid, uint32_t gid, uint16_t fsmode);
    void set_default_stat_cfg_for_wiiu_savedata(Title *title, bool isBackup);
    bool set_default_stat_cfg_for_vwii_savedata(Title *title, bool isBackup);
    void unload_statManager();
    void enable_flags_for_restore();
    void enable_flags_for_backup();
    void enable_flags_for_copy();
    void disable_all_flags();
    class StatData {
    public:
        StatData(uint32_t uid, uint32_t gid, uint16_t fsmode) : uid(uid), gid(gid), fsmode(fsmode) {}
        uint32_t uid;
        uint32_t gid;
        uint16_t fsmode;
    };

    inline StatData *default_file_stat = new StatManager::StatData(0, 0, 0);

    inline bool use_legacy_stat_cfg = false;

    inline std::string device{};

    inline bool enable_set_stat = false;
    inline bool enable_get_stat = false;
    inline bool enable_copy_stat = false;
    inline bool enable_filtered_stat = false;
    inline bool needs_profile_translation = false;

    inline std::string source_profile_subpath{};
    inline std::string target_profile_subpath{};
    inline std::string common_subpath{}; // set when common is restored together with a profile

    inline std::string allowed_stat_root{};

    inline int files_with_666 = 0; // their owner or mode could not be set in the current task

    inline FILE *stat_file_handle = nullptr;
    inline std::string statFilePath{};

    inline const std::string savemii_stat_info_file = "savemii_cfg_statInfo.out";

    inline std::string get_savemii_stat_info_file_path(const std::string & path) { return path + "/" + savemii_stat_info_file ;};

} // namespace StatManager
