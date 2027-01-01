#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <utils/CustomTypes.h>
#include <vector>

enum eBatchJobState {
    NOT_TRIED = 0,
    ABORTED = 1,
    OK = 2,
    WR = 3,
    KO = 4,
    OK_NO_DATA = 5
};

enum eFileNameStyle {
    Unknown,
    HiLo,
    titleName
};

struct DataSourceInfo {
    bool hasSavedata = false;
    bool candidateToBeProcessed = false;
    bool candidateForBackup = false;
    bool selectedToBeProcessed = false;
    bool selectedForBackup = false;
    bool hasProfileSavedata = false;
    bool hasCommonSavedata = false;
    eBackupFormat backupFormat = FILES;
    eBatchJobState batchJobState = NOT_TRIED;
    eBatchJobState batchBackupState = NOT_TRIED;
    int lastErrCode = 0;
};

struct Title {
    uint32_t highID = 0;
    uint32_t lowID = 0;
    uint32_t vWiiLowID = 0;
    uint32_t vWiiHighID = 0;
    uint16_t listID = 0;
    uint16_t indexID = 0;
    char shortName[256] = {0};
    char longName[512] = {0};
    char productCode[5] = {0};
    char vWiiInjectProductCode[5] = {0};
    bool saveInit = false;
    bool isTitleOnUSB = false;
    bool isTitleDupe = false;
    bool is_Wii = false;
    bool is_Inject = false;
    bool noFwImg = false;
    bool is_WiiUSysTitle = false;
    bool is_GameCube = false;
    uint16_t dupeID = 0;
    uint8_t *iconBuf = 0;
    uint64_t accountSaveSize = 0;
    uint64_t commonSaveSize = 0;
    uint32_t groupID = 0;
    DataSourceInfo currentDataSource;
    char titleNameBasedDirName[256] = {0};
    eFileNameStyle fileNameStyle = titleName;
    bool shortName_from_title_data = false;
    bool badMetadata = false;
    uint32_t appLowID = 0; // id of the application, if its savedata folder has another one

    uint32_t applicationID() const { return appLowID != 0 ? appLowID : lowID; }
};

struct Saves {
    uint32_t highID;
    uint32_t lowID;
    uint32_t appLowID;
    uint8_t dev;
    bool found;
};

namespace TitleUtils {

    inline int wiiuTitlesCount = 0, wiiuSysTitlesCount = 0, vWiiTitlesCount = 0;

    inline Title *wiiutitles = nullptr;
    inline Title *wiititles = nullptr;
    inline Title *wiiusystitles = nullptr;

    Title *loadWiiTitles();
    Title *loadWiiUTitles(int run);
    Title *loadWiiUSysTitles(int run);

    bool get_vWiiHighId_from_rvlt_tmd(Title *title);
    bool guess_vWiiHighId_for_injects(Title *title);
    bool guess_uninitialized_vwii_title_name_from_backup(Title *titles, int titles_count);

    void unloadTitles(Title *titles, int count);

    template<class It>
    void sortTitle(It titles, It last, int tsort = 1, bool sortAscending = true);

    int32_t loadTitleIcon(const std::string &icon_path, std::vector<uint8_t> &iconBuf, bool isWii);
    int32_t loadTitleIcon(Title *title) __attribute__((hot));
    bool verifyWiiUIconFormat(Title *title);

    void setTitleNameBasedDirName(Title *title);

    void reset_backup_state(Title *titles, int title_count);

    template<class It>
    void sortTitle(It titles, It last, int tsort /*= 1*/, bool sortAscending /*= true*/) {
        switch (tsort) {
            case 0:
                std::ranges::sort(titles, last, std::ranges::less{}, &Title::listID);
                break;
            case 1: {
                const auto proj = [](const Title &title) {
                    return std::string_view(title.shortName);
                };
                if (sortAscending) {
                    std::ranges::sort(titles, last, std::ranges::less{}, proj);
                } else {
                    std::ranges::sort(titles, last, std::ranges::greater{}, proj);
                }
                break;
            }
            case 2:
                // group by storage (USB/NAND order follows sortAscending), name ascending within each group
                std::ranges::sort(titles, last, [sortAscending](const auto &a, const auto &b) {
                    if (a.isTitleOnUSB != b.isTitleOnUSB)
                        return sortAscending ? (a.isTitleOnUSB < b.isTitleOnUSB) : (a.isTitleOnUSB > b.isTitleOnUSB);
                    return std::string_view(a.shortName) < std::string_view(b.shortName);
                });
                break;
            case 3: {
                const auto proj = [](const Title &title) {
                    return std::make_tuple(title.isTitleOnUSB,
                                           std::string_view(title.shortName));
                };
                if (sortAscending) {
                    std::ranges::sort(titles, last, std::ranges::less{}, proj);
                } else {
                    std::ranges::sort(titles, last, std::ranges::greater{}, proj);
                }
                break;
            }
            default:
                break;
        }

        for (Title *title = titles; title < last; title++) {
            if (title->isTitleDupe) {
                for (int id = 0; id < last - titles; id++) {
                    if (titles[id].indexID == title->dupeID) {
                        title->dupeID = id;
                        break;
                    }
                }
            }
        }
        for (int id = 0; id < last - titles; id++)
            titles[id].indexID = id;
    };

    bool get_vwii_title_name(const std::string &banner_path, std::string &title_name);
    bool get_wiiu_title_name(const std::string &meta_path, std::string &title_name);

} // namespace TitleUtils