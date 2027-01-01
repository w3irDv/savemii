#include <Metadata.h>
#include <algorithm>
#include <coreinit/debug.h>
#include <coreinit/mcp.h>
#include <cstdint>
#include <cstring>
#include <dirent.h>
#include <icon.h>
#include <malloc.h>
#include <savemng.h>
#include <stdlib.h>
#include <string>
#include <sys/stat.h>
#include <utils/Colors.h>
#include <utils/ConsoleUtils.h>
#include <utils/EscapeFAT32Utils.h>
#include <utils/FSUtils.h>
#include <utils/LanguageUtils.h>
#include <utils/StartupUtils.h>
#include <utils/StringUtils.h>
#include <utils/TitleUtils.h>

extern const char *backupPath;

//#define STRESS
#ifdef STRESS
#include <algorithm>
#include <tga_reader/tga_reader.h>
#define MAXTITLES 300
#endif

template<typename T, size_t N>
static bool contains(const T (&arr)[N], const T &element) {
    for (const auto &elem : arr) {
        if (elem == element) {
            return true;
        }
    }
    return false;
}

// value just past the tag's '>' (+skip more), or nullptr if tag/'>' absent
static const char *xmlValue(const char *xml, const char *tag, int skip = 1) {
    const char *p = strstr(xml, tag);
    if (p == nullptr)
        return nullptr;
    p = strchr(p, '>');
    return p != nullptr && strlen(p) >= (size_t) skip ? p + skip : nullptr;
}

// bounded copy of the value up to '<' into dst[dstSize]
static void copyXmlField(char *dst, size_t dstSize, const char *src) {
    size_t n = strcspn(src, "<");
    if (n >= dstSize)
        n = dstSize - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

Title *TitleUtils::loadWiiUTitles(int run) {
    static char *tList;
    static uint32_t receivedCount;
    const uint32_t highIDs[2] = {0x00050000, 0x00050002};
    const uint32_t vWiiHighIDs[3] = {0x00010000, 0x00010001, 0x00010004};
    // Source: haxchi installer
    if (run == 0) {
        int mcp_handle = MCP_Open();
        int count = MCP_TitleCount(mcp_handle);
        int listSize = count * 0x61;
        tList = (char *) memalign(32, listSize);
        memset(tList, 0, listSize);
        receivedCount = count;
        MCP_TitleList(mcp_handle, &receivedCount, (MCPTitleListType *) tList, listSize);
        MCP_Close(mcp_handle);
        return nullptr;
    }

    int usable = receivedCount;
    int j = 0;
    auto *savesl = (Saves *) malloc(receivedCount * sizeof(Saves));
    if (savesl == nullptr) {
        Console::showMessage(ERROR_SHOW, _("Out of memory."));
        return nullptr;
    }
    for (uint32_t i = 0; i < receivedCount; i++) {
        char *element = tList + (i * 0x61);
        savesl[j].highID = *(uint32_t *) (element);
        bool isUSB = (memcmp(element + 0x56, "usb", 4) == 0);
        bool isMLC = (memcmp(element + 0x56, "mlc", 4) == 0);
        if (!contains(highIDs, savesl[j].highID) || !(isUSB || isMLC)) {
            usable--;
            continue;
        }
        savesl[j].lowID = *(uint32_t *) (element + 4);
        savesl[j].dev = static_cast<uint8_t>(isMLC); // 0 = usb, 1 = nand

        savesl[j].found = false;
        j++;
    }

    auto *savesl_tmp = (Saves *) realloc(savesl, usable * sizeof(Saves));
    if (savesl_tmp) {
        savesl = savesl_tmp;
    } else {
        free(savesl);
        Console::showMessage(ERROR_SHOW, _("Out of memory."));
        return nullptr;
    }

    int foundCount = 0;
    int pos = 0;
    int tNoSave = usable;
    for (int i = 0; i <= 1; i++) {
        for (uint8_t a = 0; a < 2; a++) {
            std::string path = StringUtils::stringFormat("%s/usr/save/%08x", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a]);
            DIR *dir = opendir(path.c_str());
            if (dir != nullptr) {
                struct dirent *data;
                while ((data = readdir(dir)) != nullptr) {
                    if (data->d_name[0] == '.')
                        continue;

                    path = StringUtils::stringFormat("%s/usr/save/%08x/%s/user", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a], data->d_name);
                    if (FSUtils::checkEntry(path.c_str()) == 2) {
                        path = StringUtils::stringFormat("%s/usr/save/%08x/%s/meta/meta.xml", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a],
                                                         data->d_name);
                        if (FSUtils::checkEntry(path.c_str()) == 1) {
                            for (int ii = 0; ii < usable; ii++) {
                                if (contains(highIDs, savesl[ii].highID) &&
                                    (strtoul(data->d_name, nullptr, 16) == savesl[ii].lowID) &&
                                    savesl[ii].dev == i) {
                                    savesl[ii].found = true;
                                    tNoSave--;
                                    break;
                                }
                            }
                            foundCount++;
                        }
                    }
                }
                closedir(dir);
            }
        }
    }

    foundCount += tNoSave;
    auto *saves = (Saves *) malloc((foundCount) * sizeof(Saves));
    if (saves == nullptr) {
        Console::showMessage(ERROR_SHOW, _("Out of memory."));
        return nullptr;
    }

    for (uint8_t a = 0; a < 2; a++) {
        for (int i = 0; i <= 1; i++) {
            std::string path = StringUtils::stringFormat("%s/usr/save/%08x", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a]);
            DIR *dir = opendir(path.c_str());
            if (dir != nullptr) {
                struct dirent *data;
                while ((data = readdir(dir)) != nullptr) {
                    if (data->d_name[0] == '.')
                        continue;

                    path = StringUtils::stringFormat("%s/usr/save/%08x/%s/user", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a], data->d_name);
                    if (FSUtils::checkEntry(path.c_str()) != 2)
                        continue;

                    path = StringUtils::stringFormat("%s/usr/save/%08x/%s/meta/meta.xml", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a],
                                                     data->d_name);
                    if (FSUtils::checkEntry(path.c_str()) == 1) {
                        saves[pos].highID = highIDs[a];
                        saves[pos].lowID = strtoul(data->d_name, nullptr, 16);
                        saves[pos].dev = i;
                        saves[pos].found = false;
                        pos++;
                    }
                }
                closedir(dir);
            }
        }
    }

    for (int i = 0; i < usable; i++) {
        if (!savesl[i].found) {
            saves[pos].highID = savesl[i].highID;
            saves[pos].lowID = savesl[i].lowID;
            saves[pos].dev = savesl[i].dev;
            saves[pos].found = true;
            pos++;
        }
    }

#ifndef STRESS
    auto *titles = (Title *) malloc(foundCount * sizeof(Title));
#else
    auto *titles = (Title *) malloc(std::max(foundCount, MAXTITLES) * sizeof(Title));
#endif
    if (titles == nullptr) {
        Console::showMessage(ERROR_SHOW, _("Out of memory."));
        return nullptr;
    }

    for (int i = 0; i < foundCount; i++) {
        uint32_t highID = saves[i].highID;
        uint32_t lowID = saves[i].lowID;
        bool isTitleOnUSB = saves[i].dev == 0u;

        const std::string path = StringUtils::stringFormat("%s/usr/%s/%08x/%08x/meta/meta.xml", isTitleOnUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:",
                                                           saves[i].found ? "title" : "save", highID, lowID);
        titles[wiiuTitlesCount] = Title{};
        titles[wiiuTitlesCount].highID = highID;
        titles[wiiuTitlesCount].lowID = lowID;
        titles[wiiuTitlesCount].saveInit = !saves[i].found;

        titles[wiiuTitlesCount].shortName_from_title_data = false;
        titles[wiiuTitlesCount].badMetadata = false;

        char *xmlBuf = nullptr;
        if (FSUtils::loadFile(path.c_str(), (uint8_t **) &xmlBuf) > 0) {
            Title &t = titles[wiiuTitlesCount];
            bool badMeta = false;
            const char *v;
            char numBuf[32];

            memset(t.productCode, 0, sizeof(t.productCode));
            if ((v = xmlValue(xmlBuf, "product_code", 7)) != nullptr)
                copyXmlField(t.productCode, sizeof(t.productCode), v);
            else
                badMeta = true;

            if ((v = xmlValue(xmlBuf, "account_save_size")) != nullptr) {
                copyXmlField(numBuf, sizeof(numBuf), v);
                t.accountSaveSize = strtoull(numBuf, nullptr, 16);
            } else
                badMeta = true;

            if ((v = xmlValue(xmlBuf, "common_save_size")) != nullptr) {
                copyXmlField(numBuf, sizeof(numBuf), v);
                t.commonSaveSize = strtoull(numBuf, nullptr, 16);
            } else
                badMeta = true;

            if ((v = xmlValue(xmlBuf, "group_id")) != nullptr) {
                copyXmlField(numBuf, sizeof(numBuf), v);
                t.groupID = strtoul(numBuf, nullptr, 16);
            } else
                badMeta = true;

            if ((v = xmlValue(xmlBuf, "reserved_flag2")) != nullptr) {
                copyXmlField(numBuf, sizeof(numBuf), v);
                t.vWiiLowID = strtoul(numBuf, nullptr, 16);
            } else
                badMeta = true;

            memset(t.shortName, 0, sizeof(t.shortName));
            v = xmlValue(xmlBuf, "shortname_en");
            if (v == nullptr || strcspn(v, "<") == 0)
                v = xmlValue(xmlBuf, "shortname_ja");
            if (v != nullptr) {
                std::string decoded = StringUtils::decodeXMLEscapeLine(std::string(v));
                copyXmlField(t.shortName, sizeof(t.shortName), decoded.c_str());
                t.shortName_from_title_data = true;
            } else
                badMeta = true;

            memset(t.longName, 0, sizeof(t.longName));
            v = xmlValue(xmlBuf, "longname_en");
            if (v == nullptr || strcspn(v, "<") == 0)
                v = xmlValue(xmlBuf, "longname_ja");
            if (v != nullptr) {
                std::string decoded = StringUtils::decodeXMLEscapeLine(std::string(v));
                copyXmlField(t.longName, sizeof(t.longName), decoded.c_str());
            } else
                badMeta = true;

            free(xmlBuf);

            if (badMeta) {
                t.badMetadata = true;
                t.accountSaveSize = 0;
                t.commonSaveSize = 0;
                t.groupID = 0;
                t.vWiiLowID = 0;
            }
        }
        if (strlen(titles[wiiuTitlesCount].shortName) == 0u) {
            sprintf(titles[wiiuTitlesCount].shortName, "%08x%08x",
                    titles[wiiuTitlesCount].highID,
                    titles[wiiuTitlesCount].lowID);
            titles[wiiuTitlesCount].shortName_from_title_data = false;
        }
        if (titles[wiiuTitlesCount].badMetadata) {
            std::string marked = std::string(_("CORRUPTED METADATA")) + " - " + titles[wiiuTitlesCount].shortName;
            strlcpy(titles[wiiuTitlesCount].shortName, marked.c_str(), sizeof(titles[wiiuTitlesCount].shortName));
            titles[wiiuTitlesCount].shortName_from_title_data = false;
        }

        titles[wiiuTitlesCount].isTitleDupe = false;
        for (int i = 0; i < wiiuTitlesCount; i++) {
            if ((titles[i].highID == highID) && (titles[i].lowID == lowID)) {
                titles[wiiuTitlesCount].isTitleDupe = true;
                titles[wiiuTitlesCount].dupeID = i;
                titles[i].isTitleDupe = true;
                titles[i].dupeID = wiiuTitlesCount;
            }
        }

        titles[wiiuTitlesCount].is_Wii = ((highID & 0xFFFFFFF0) == 0x00010000);
        titles[wiiuTitlesCount].isTitleOnUSB = isTitleOnUSB;
        titles[wiiuTitlesCount].listID = wiiuTitlesCount;
        titles[wiiuTitlesCount].indexID = wiiuTitlesCount;
        int32_t iconSize = TitleUtils::loadTitleIcon(&titles[wiiuTitlesCount]);
        if (iconSize < 0)
            titles[wiiuTitlesCount].iconBuf = nullptr;
        else if (iconSize < 0x11 || !TitleUtils::verifyWiiUIconFormat(&titles[wiiuTitlesCount])) {
            free(titles[wiiuTitlesCount].iconBuf);
            titles[wiiuTitlesCount].iconBuf = nullptr;
        }

        titles[wiiuTitlesCount].is_WiiUSysTitle = false;

        titles[wiiuTitlesCount].vWiiHighID = 0;
        std::string fwpath = StringUtils::stringFormat("%s/usr/title/000%x/%x/code/fw.img",
                                                       titles[wiiuTitlesCount].isTitleOnUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:",
                                                       titles[wiiuTitlesCount].highID,
                                                       titles[wiiuTitlesCount].lowID);
        if (FSUtils::checkEntry(fwpath.c_str()) != 0) {
            titles[wiiuTitlesCount].noFwImg = true;
            titles[wiiuTitlesCount].is_Inject = true;
            memcpy(titles[wiiuTitlesCount].vWiiInjectProductCode, &titles[wiiuTitlesCount].vWiiLowID, 4);
            for (int ii = 0; ii < 4; ii++)
                if (titles[wiiuTitlesCount].vWiiInjectProductCode[ii] < 32)
                    titles[wiiuTitlesCount].vWiiInjectProductCode[ii] = '.';
            titles[wiiuTitlesCount].vWiiInjectProductCode[4] = 0;
            for (uint32_t vWiiHighID : vWiiHighIDs) {
                // Look for installed or Savedata content
                std::string path = StringUtils::stringFormat("storage_slcc01:/title/%08x/%08x", vWiiHighID, titles[wiiuTitlesCount].vWiiLowID);
                if (FSUtils::checkEntry(path.c_str()) == 2) {
                    titles[wiiuTitlesCount].vWiiHighID = vWiiHighID;
                    // Look for Savedata
                    path = StringUtils::stringFormat("storage_slcc01:/title/%08x/%08x/content/title.tmd", vWiiHighID, titles[wiiuTitlesCount].vWiiLowID);
                    if (FSUtils::checkEntry(path.c_str()) == 1) {
                        titles[wiiuTitlesCount].saveInit = true;
                        break;
                    }
                }
            }
            if (titles[wiiuTitlesCount].vWiiHighID == 0) {
                // Donwloadable channels (VC & WiiWare) have been already identified, lets decide if this can be disc based (wii or gc). Unidentfied content is lest as vWiiHighId = 0.
                if (!get_vWiiHighId_from_rvlt_tmd(&titles[wiiuTitlesCount]))
                    guess_vWiiHighId_for_injects(&titles[wiiuTitlesCount]);
            }
            // Finally, identify Gamecube
            switch (titles[wiiuTitlesCount].vWiiInjectProductCode[0]) {
                case 'G':
                case 'D':
                    titles[wiiuTitlesCount].is_GameCube = true;
                    break;
                case 'P':                                                 // It could also be a TurboGrafx-16, but if the title is installed, it has benn already marked with TGX vWiiHighID
                    if (titles[wiiuTitlesCount].vWiiHighID == 0x00010000) // promotional GC disc
                        titles[wiiuTitlesCount].is_GameCube = true;
                    else
                        titles[wiiuTitlesCount].is_GameCube = false; // (alrady istalled, may be initialized) TurboGrafx-16 downloadable channel
                    break;
                default:
                    titles[wiiuTitlesCount].is_GameCube = false;
                    break;
            }
        } else {
            titles[wiiuTitlesCount].noFwImg = false;
            titles[wiiuTitlesCount].is_Inject = false;
            titles[wiiuTitlesCount].is_GameCube = false;
        }

        setTitleNameBasedDirName(&titles[wiiuTitlesCount]);

        wiiuTitlesCount++;

        if (wiiuTitlesCount == 1 || wiiuTitlesCount % 10 == 0) {
            DrawUtils::beginDraw();
            DrawUtils::clear(COLOR_BLACK);
            StartupUtils::disclaimer();
            DrawUtils::drawTGA(300, 160, 1, icon_tga);
            DrawUtils::setFontColor(COLOR_TEXT);
            Console::consolePrintPosAligned(10, 0, 1, _("Loaded %i Wii U titles."), wiiuTitlesCount);
            DrawUtils::endDraw();
        }
    }

    free(savesl);
    free(saves);
    free(tList);

#ifdef STRESS
    for (int i = wiiuTitlesCount; i < MAXTITLES; i++) {
        titles[i].highID = titles[i - wiiuTitlesCount].highID;
        titles[i].lowID = titles[i - wiiuTitlesCount].lowID + i / wiiuTitlesCount;
        titles[i].vWiiLowID = 0;
        titles[i].is_Wii = titles[i - wiiuTitlesCount].is_Wii;
        titles[i].isTitleOnUSB = titles[i - wiiuTitlesCount].isTitleOnUSB;
        titles[i].isTitleDupe = titles[i - wiiuTitlesCount].isTitleDupe;
        titles[i].listID = titles[i - wiiuTitlesCount].listID;
        titles[i].indexID = titles[i - wiiuTitlesCount].indexID;
        titles[i].dupeID = titles[i - wiiuTitlesCount].dupeID;
        titles[i].noFwImg = titles[i - wiiuTitlesCount].noFwImg;
        titles[i].saveInit = titles[i - wiiuTitlesCount].saveInit;
        sprintf(titles[i].shortName, "%s", titles[i - wiiuTitlesCount].shortName);
        sprintf(titles[i].longName, "%s", titles[i - wiiuTitlesCount].longName);
        sprintf(titles[i].productCode, "%s", titles[i - wiiuTitlesCount].productCode);
        titles[i].accountSaveSize = titles[i - wiiuTitlesCount].accountSaveSize;
        titles[i].groupID = titles[i - wiiuTitlesCount].groupID;

        if (titles[i - wiiuTitlesCount].iconBuf != nullptr) {
            int tgaSize = 4 * tgaGetWidth(titles[i - wiiuTitlesCount].iconBuf) *
                          tgaGetHeight(titles[i - wiiuTitlesCount].iconBuf);
            titles[i].iconBuf = (uint8_t *) malloc(tgaSize);
            memcpy(titles[i].iconBuf, titles[i - wiiuTitlesCount].iconBuf, tgaSize);
        } else {
            titles[i].iconBuf = nullptr;
        }
    }
    wiiuTitlesCount = std::max(wiiuTitlesCount, MAXTITLES);
#endif

    return titles;
}

Title *TitleUtils::loadWiiTitles() {
    const char *highIDs[3] = {"00010000", "00010001", "00010004"};
    bool found = false;
    uint32_t blacklist[5][2] = {{0x00010000, 0x00555044}, {0x00010000, 0x00555045}, {0x00010000, 0x0055504A}, {0x00010001, 0x48424344}, {0x00010001, 0x554E454F}};

    std::string pathW;
    for (auto &highID : highIDs) {
        pathW = StringUtils::stringFormat("storage_slcc01:/title/%s", highID);
        DIR *dir = opendir(pathW.c_str());
        if (dir != nullptr) {
            struct dirent *data;
            while ((data = readdir(dir)) != nullptr) {
                for (auto *blacklistedID : blacklist) {
                    if (blacklistedID[0] == strtoul(highID, nullptr, 16)) {
                        if (blacklistedID[1] == strtoul(data->d_name, nullptr, 16)) {
                            found = true;
                            break;
                        }
                    }
                }
                if (found) {
                    found = false;
                    continue;
                }

                vWiiTitlesCount++;
            }
            closedir(dir);
        }
    }
    if (vWiiTitlesCount == 0)
        return nullptr;

    auto *titles = (Title *) malloc(vWiiTitlesCount * sizeof(Title));
    if (titles == nullptr) {
        Console::showMessage(ERROR_SHOW, _("Out of memory."));
        return nullptr;
    }

    int i = 0;
    for (auto &highID : highIDs) {
        pathW = StringUtils::stringFormat("storage_slcc01:/title/%s", highID);
        DIR *dir = opendir(pathW.c_str());
        if (dir != nullptr) {
            struct dirent *data;
            while ((data = readdir(dir)) != nullptr) {
                for (auto &blacklistedID : blacklist) {
                    if (blacklistedID[0] == strtoul(highID, nullptr, 16)) {
                        if (blacklistedID[1] == strtoul(data->d_name, nullptr, 16)) {
                            found = true;
                            break;
                        }
                    }
                }
                if (found) {
                    found = false;
                    continue;
                }

                errno = SUCCESS;
                titles[i] = Title{};
                titles[i].highID = strtoul(highID, nullptr, 16);
                titles[i].lowID = strtoul(data->d_name, nullptr, 16);
                if (errno == EINVAL || errno == ERANGE)
                    continue;
                titles[i].badMetadata = false;
                memcpy(titles[i].productCode, &titles[i].lowID, 4);
                for (int ii = 0; ii < 4; ii++)
                    if (titles[i].productCode[ii] == 0)
                        titles[i].productCode[ii] = '.';
                titles[i].productCode[4] = 0;

                const std::string path = StringUtils::stringFormat("storage_slcc01:/title/%s/%s/data/banner.bin",
                                                                   highID, data->d_name);
                bool hasBanner = false;
                bool shortName_from_title_data = false;
                FILE *file = fopen(path.c_str(), "rb");
                if (file != nullptr) {
                    titles[i].saveInit = true;
                    fseek(file, 0x20, SEEK_SET);
                    auto *bnrBuf = (uint16_t *) malloc(0x80);
                    if (bnrBuf != nullptr) {
                        memset(bnrBuf, 0, 0x80);
                        fread(bnrBuf, 0x02, 0x40, file);
                        memset(titles[i].shortName, 0, sizeof(titles[i].shortName));
                        for (int j = 0, k = 0; j < 0x20; j++) {
                            if (bnrBuf[j] < 0x80) {
                                titles[i].shortName[k++] = (char) bnrBuf[j];
                            } else if ((bnrBuf[j] & 0xF000) > 0) {
                                titles[i].shortName[k++] = 0xE0 | ((bnrBuf[j] & 0xF000) >> 12);
                                titles[i].shortName[k++] = 0x80 | ((bnrBuf[j] & 0xFC0) >> 6);
                                titles[i].shortName[k++] = 0x80 | (bnrBuf[j] & 0x3F);
                            } else if (bnrBuf[j] < 0x400) {
                                titles[i].shortName[k++] = 0xC0 | ((bnrBuf[j] & 0x3C0) >> 6);
                                titles[i].shortName[k++] = 0x80 | (bnrBuf[j] & 0x3F);
                            } else {
                                titles[i].shortName[k++] = 0xD0 | ((bnrBuf[j] & 0x3C0) >> 6);
                                titles[i].shortName[k++] = 0x80 | (bnrBuf[j] & 0x3F);
                            }
                            shortName_from_title_data = true;
                        }
                        if (strlen(titles[i].shortName) == 0u) {
                            sprintf(titles[i].shortName, "%08x%08x",
                                    titles[i].highID,
                                    titles[i].lowID);
                            shortName_from_title_data = false;
                        }

                        memset(titles[i].longName, 0, sizeof(titles[i].longName));
                        for (int j = 0x20, k = 0; j < 0x40; j++) {
                            if (bnrBuf[j] < 0x80) {
                                titles[i].longName[k++] = (char) bnrBuf[j];
                            } else if ((bnrBuf[j] & 0xF000) > 0) {
                                titles[i].longName[k++] = 0xE0 | ((bnrBuf[j] & 0xF000) >> 12);
                                titles[i].longName[k++] = 0x80 | ((bnrBuf[j] & 0xFC0) >> 6);
                                titles[i].longName[k++] = 0x80 | (bnrBuf[j] & 0x3F);
                            } else if (bnrBuf[j] < 0x400) {
                                titles[i].longName[k++] = 0xC0 | ((bnrBuf[j] & 0x3C0) >> 6);
                                titles[i].longName[k++] = 0x80 | (bnrBuf[j] & 0x3F);
                            } else {
                                titles[i].longName[k++] = 0xD0 | ((bnrBuf[j] & 0x3C0) >> 6);
                                titles[i].longName[k++] = 0x80 | (bnrBuf[j] & 0x3F);
                            }
                        }
                        hasBanner = true;

                        free(bnrBuf);
                    }
                    fclose(file);
                } else {
                    sprintf(titles[i].shortName, _("%s [%s%s] (No banner.bin)"), titles[i].productCode, highID,
                            data->d_name);
                    memset(titles[i].longName, 0, sizeof(titles[i].longName));
                    hasBanner = false;
                }


                const std::string tmdPath = StringUtils::stringFormat("storage_slcc01:/title/%s/%s/content/title.tmd",
                                                                      highID, data->d_name);
                if (FSUtils::checkEntry(tmdPath.c_str()) == 1)
                    titles[i].saveInit = true;
                else
                    titles[i].saveInit = false;


                titles[i].vWiiHighID = titles[i].highID;
                titles[i].vWiiLowID = titles[i].lowID;
                titles[i].is_Wii = true;
                titles[i].noFwImg = true;
                titles[i].is_Inject = false;
                titles[i].is_WiiUSysTitle = false;
                titles[i].is_GameCube = false;

                titles[i].listID = i;
                titles[i].indexID = i;
                titles[i].isTitleOnUSB = false;
                titles[i].isTitleDupe = false;
                titles[i].dupeID = 0;
                if (!hasBanner || (TitleUtils::loadTitleIcon(&titles[i]) < 0))
                    titles[i].iconBuf = nullptr;

                titles[i].shortName_from_title_data = shortName_from_title_data;
                setTitleNameBasedDirName(&titles[i]);
                i++;

                if (i == 1 || i % 10 == 0) {
                    DrawUtils::beginDraw();
                    DrawUtils::clear(COLOR_BLACK);
                    StartupUtils::disclaimer();
                    DrawUtils::drawTGA(300, 160, 1, icon_tga);
                    DrawUtils::setFontColor(COLOR_TEXT);
                    Console::consolePrintPosAligned(10, 0, 1, _("Loaded %i Wii U titles."), wiiuTitlesCount);
                    Console::consolePrintPosAligned(11, 0, 1, _("Loaded %i Wii titles."), i);
                    DrawUtils::endDraw();
                }
            }
            closedir(dir);
        }
    }

    return titles;
}


static Saves *findSameTitle(Saves *first, Saves *last, const Saves &save) {
    return std::find_if(first, last, [&save](const Saves &s) { return s.highID == save.highID && s.lowID == save.lowID && s.dev == save.dev; });
}

/// @brief An applet (00050030) has its savedata in the folder that ends in 00, and its own id ends in the version of the system: 09, 0A or FF.
/// Several versions can be installed: only the one of the newest system is kept
/// @param titles the installed titles that are already in the list
/// @return false if another version of the same applet is already in the list
static bool addApplet(Saves *titles, int count, Saves &applet) {
    const auto version = [](const Saves &s) { return (s.appLowID & 0xff) == 0xff ? 0 : s.appLowID & 0xff; }; // FF is only used if there is no other

    applet.lowID &= ~0xffu;
    Saves *other = findSameTitle(titles, titles + count, applet);
    if (other == titles + count)
        return true;
    if (version(applet) > version(*other))
        other->appLowID = applet.appLowID;
    return false;
}

Title *TitleUtils::loadWiiUSysTitles(int run) {
    static char *tList;
    static uint32_t receivedCount;
    const uint32_t highIDs[2] = {0x00050010, 0x00050030};
    //const uint32_t vWiiHighIDs[3] = {0x00010000, 0x00010001, 0x00010004}; // DBG - TO DELETE
    // Source: haxchi installer
    if (run == 0) {
        int mcp_handle = MCP_Open();
        int count = MCP_TitleCount(mcp_handle);
        int listSize = count * 0x61;
        tList = (char *) memalign(32, listSize);
        memset(tList, 0, listSize);
        receivedCount = count;
        MCP_TitleList(mcp_handle, &receivedCount, (MCPTitleListType *) tList, listSize);
        MCP_Close(mcp_handle);
        return nullptr;
    }

    int usable = receivedCount;
    int j = 0;
    auto *savesl = (Saves *) malloc(receivedCount * sizeof(Saves));
    if (savesl == nullptr) {
        Console::showMessage(ERROR_SHOW, _("Out of memory."));
        return nullptr;
    }
    for (uint32_t i = 0; i < receivedCount; i++) {
        char *element = tList + (i * 0x61);
        savesl[j].highID = *(uint32_t *) (element);
        bool isUSB = (memcmp(element + 0x56, "usb", 4) == 0);
        bool isMLC = (memcmp(element + 0x56, "mlc", 4) == 0);
        if (!contains(highIDs, savesl[j].highID) || !(isUSB || isMLC)) {
            usable--;
            continue;
        }
        savesl[j].lowID = *(uint32_t *) (element + 4);
        savesl[j].appLowID = savesl[j].lowID;
        savesl[j].dev = static_cast<uint8_t>(isMLC); // 0 = usb, 1 = nand

        savesl[j].found = false;
        if (savesl[j].highID == 0x00050030 && !addApplet(savesl, j, savesl[j])) {
            usable--;
            continue;
        }
        j++;
    }

    auto *savesl_tmp = (Saves *) realloc(savesl, usable * sizeof(Saves));
    if (savesl_tmp) {
        savesl = savesl_tmp;
    } else {
        free(savesl);
        Console::showMessage(ERROR_SHOW, _("Out of memory."));
        return nullptr;
    }

    int foundCount = 0;
    int pos = 0;
    int tNoSave = usable;
    for (int i = 0; i <= 1; i++) {
        for (uint8_t a = 0; a < 2; a++) {
            std::string path = StringUtils::stringFormat("%s/usr/save/%08x", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a]);
            DIR *dir = opendir(path.c_str());
            if (dir != nullptr) {
                struct dirent *data;
                while ((data = readdir(dir)) != nullptr) {
                    if (data->d_name[0] == '.')
                        continue;

                    path = StringUtils::stringFormat("%s/usr/save/%08x/%s/user", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a], data->d_name);
                    if (FSUtils::checkEntry(path.c_str()) == 2) {
                        path = StringUtils::stringFormat("%s/usr/save/%08x/%s/meta/meta.xml", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a],
                                                         data->d_name);
                        if (FSUtils::checkEntry(path.c_str()) == 1) {
                            for (int ii = 0; ii < usable; ii++) {
                                if (savesl[ii].highID == highIDs[a] &&
                                    (strtoul(data->d_name, nullptr, 16) == savesl[ii].lowID) &&
                                    savesl[ii].dev == i) {
                                    savesl[ii].found = true;
                                    tNoSave--;
                                    break;
                                }
                            }
                            foundCount++;
                        }
                    }
                }
                closedir(dir);
            }
        }
    }

    foundCount += tNoSave;
    auto *saves = (Saves *) malloc((foundCount) * sizeof(Saves));
    if (saves == nullptr) {
        Console::showMessage(ERROR_SHOW, _("Out of memory."));
        return nullptr;
    }

    for (uint8_t a = 0; a < 2; a++) {
        for (int i = 0; i <= 1; i++) {
            std::string path = StringUtils::stringFormat("%s/usr/save/%08x", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a]);
            DIR *dir = opendir(path.c_str());
            if (dir != nullptr) {
                struct dirent *data;
                while ((data = readdir(dir)) != nullptr) {
                    if (data->d_name[0] == '.')
                        continue;

                    path = StringUtils::stringFormat("%s/usr/save/%08x/%s/user", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a], data->d_name);
                    if (FSUtils::checkEntry(path.c_str()) != 2)
                        continue;

                    path = StringUtils::stringFormat("%s/usr/save/%08x/%s/meta/meta.xml", (i == 0) ? FSUtils::getUSB().c_str() : "storage_mlc01:", highIDs[a],
                                                     data->d_name);
                    if (FSUtils::checkEntry(path.c_str()) == 1) {
                        saves[pos].highID = highIDs[a];
                        saves[pos].lowID = strtoul(data->d_name, nullptr, 16);
                        saves[pos].dev = i;
                        saves[pos].found = false;
                        const Saves *installed = findSameTitle(savesl, savesl + usable, saves[pos]);
                        saves[pos].appLowID = installed != savesl + usable ? installed->appLowID : saves[pos].lowID;
                        pos++;
                    }
                }
                closedir(dir);
            }
        }
    }

    for (int i = 0; i < usable; i++) {
        if (!savesl[i].found) {
            saves[pos].highID = savesl[i].highID;
            saves[pos].lowID = savesl[i].lowID;
            saves[pos].appLowID = savesl[i].appLowID;
            saves[pos].dev = savesl[i].dev;
            saves[pos].found = true;
            pos++;
        }
    }

#ifndef STRESS
    auto *titles = (Title *) malloc(foundCount * sizeof(Title));
#else
    auto *titles = (Title *) malloc(std::max(foundCount, MAXTITLES) * sizeof(Title));
#endif
    if (titles == nullptr) {
        Console::showMessage(ERROR_SHOW, _("Out of memory."));
        return nullptr;
    }

    for (int i = 0; i < foundCount; i++) {
        uint32_t highID = saves[i].highID;
        uint32_t lowID = saves[i].lowID;
        bool isTitleOnUSB = saves[i].dev == 0u;

        // DBG - One Diff
        const std::string path = StringUtils::stringFormat("%s/%s/%s/%08x/%08x/meta/meta.xml", isTitleOnUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:",
                                                           saves[i].found ? "sys" : "usr", saves[i].found ? "title" : "save", highID, saves[i].found ? saves[i].appLowID : lowID);

        titles[wiiuSysTitlesCount] = Title{};
        titles[wiiuSysTitlesCount].highID = highID;
        titles[wiiuSysTitlesCount].lowID = lowID;
        titles[wiiuSysTitlesCount].appLowID = saves[i].appLowID;
        titles[wiiuSysTitlesCount].saveInit = !saves[i].found;

        titles[wiiuSysTitlesCount].shortName_from_title_data = false;
        titles[wiiuSysTitlesCount].badMetadata = false;

        char *xmlBuf = nullptr;
        if (FSUtils::loadFile(path.c_str(), (uint8_t **) &xmlBuf) > 0) {
            Title &t = titles[wiiuSysTitlesCount];
            bool badMeta = false;
            const char *v;
            char numBuf[32];

            memset(t.productCode, 0, sizeof(t.productCode));
            if ((v = xmlValue(xmlBuf, "product_code", 7)) != nullptr)
                copyXmlField(t.productCode, sizeof(t.productCode), v);
            else
                badMeta = true;

            if ((v = xmlValue(xmlBuf, "account_save_size")) != nullptr) {
                copyXmlField(numBuf, sizeof(numBuf), v);
                t.accountSaveSize = strtoull(numBuf, nullptr, 16);
            } else
                badMeta = true;

            if ((v = xmlValue(xmlBuf, "common_save_size")) != nullptr) {
                copyXmlField(numBuf, sizeof(numBuf), v);
                t.commonSaveSize = strtoull(numBuf, nullptr, 16);
            } else
                badMeta = true;

            if ((v = xmlValue(xmlBuf, "group_id")) != nullptr) {
                copyXmlField(numBuf, sizeof(numBuf), v);
                t.groupID = strtoul(numBuf, nullptr, 16);
            } else
                badMeta = true;

            memset(t.shortName, 0, sizeof(t.shortName));
            v = xmlValue(xmlBuf, "shortname_en");
            if (v == nullptr || strcspn(v, "<") == 0)
                v = xmlValue(xmlBuf, "shortname_ja");
            if (v != nullptr) {
                std::string decoded = StringUtils::decodeXMLEscapeLine(std::string(v));
                copyXmlField(t.shortName, sizeof(t.shortName), decoded.c_str());
                t.shortName_from_title_data = true;
            } else
                badMeta = true;

            memset(t.longName, 0, sizeof(t.longName));
            v = xmlValue(xmlBuf, "longname_en");
            if (v == nullptr || strcspn(v, "<") == 0)
                v = xmlValue(xmlBuf, "longname_ja");
            if (v != nullptr) {
                std::string decoded = StringUtils::decodeXMLEscapeLine(std::string(v));
                copyXmlField(t.longName, sizeof(t.longName), decoded.c_str());
            } else
                badMeta = true;

            free(xmlBuf);

            if (badMeta) {
                t.badMetadata = true;
                t.accountSaveSize = 0;
                t.commonSaveSize = 0;
                t.groupID = 0;
            }
        }
        if (strlen(titles[wiiuSysTitlesCount].shortName) == 0u) {
            sprintf(titles[wiiuSysTitlesCount].shortName, "%08x%08x",
                    titles[wiiuSysTitlesCount].highID,
                    titles[wiiuSysTitlesCount].lowID);
            titles[wiiuSysTitlesCount].shortName_from_title_data = false;
        }
        if (titles[wiiuSysTitlesCount].badMetadata) {
            std::string marked = std::string(_("CORRUPTED METADATA")) + " - " + titles[wiiuSysTitlesCount].shortName;
            strlcpy(titles[wiiuSysTitlesCount].shortName, marked.c_str(), sizeof(titles[wiiuSysTitlesCount].shortName));
            titles[wiiuSysTitlesCount].shortName_from_title_data = false;
        }

        titles[wiiuSysTitlesCount].isTitleDupe = false;
        for (int i = 0; i < wiiuSysTitlesCount; i++) {
            if ((titles[i].highID == highID) && (titles[i].lowID == lowID)) {
                titles[wiiuSysTitlesCount].isTitleDupe = true;
                titles[wiiuSysTitlesCount].dupeID = i;
                titles[i].isTitleDupe = true;
                titles[i].dupeID = wiiuSysTitlesCount;
            }
        }

        titles[wiiuSysTitlesCount].is_Wii = ((highID & 0xFFFFFFF0) == 0x00010000);
        titles[wiiuSysTitlesCount].is_WiiUSysTitle = true;
        titles[wiiuSysTitlesCount].isTitleOnUSB = isTitleOnUSB;
        titles[wiiuSysTitlesCount].listID = wiiuSysTitlesCount;
        titles[wiiuSysTitlesCount].indexID = wiiuSysTitlesCount;
        int32_t iconSize = TitleUtils::loadTitleIcon(&titles[wiiuSysTitlesCount]);
        if (iconSize < 0)
            titles[wiiuSysTitlesCount].iconBuf = nullptr;
        else if (iconSize < 0x11 || !TitleUtils::verifyWiiUIconFormat(&titles[wiiuSysTitlesCount])) {
            free(titles[wiiuSysTitlesCount].iconBuf);
            titles[wiiuSysTitlesCount].iconBuf = nullptr;
        }

        titles[wiiuSysTitlesCount].vWiiHighID = 0;
        std::string fwpath = StringUtils::stringFormat("%s/usr/title/000%x/%x/code/fw.img",
                                                       titles[wiiuSysTitlesCount].isTitleOnUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:",
                                                       titles[wiiuSysTitlesCount].highID,
                                                       titles[wiiuSysTitlesCount].lowID);
        if (FSUtils::checkEntry(fwpath.c_str()) != 0) {
            titles[wiiuSysTitlesCount].noFwImg = true;
            titles[wiiuSysTitlesCount].is_Inject = true;
            // DBG - NOT NEEDED
            /*
            for (uint32_t vWiiHighID : vWiiHighIDs) {
                std::string path = StringUtils::stringFormat("storage_slcc01:/title/%08x/%08x/content/title.tmd", vWiiHighID, titles[wiiuSysTitlesCount].vWiiLowID);
                if (FSUtils::checkEntry(path.c_str()) == 1) {
                    titles[wiiuSysTitlesCount].saveInit = true;
                    titles[wiiuSysTitlesCount].vWiiHighID = vWiiHighID;
                    break;
                }
            }
            */
        } else {
            titles[wiiuSysTitlesCount].noFwImg = false;
            titles[wiiuSysTitlesCount].is_Inject = false;
        }
        titles[wiiuSysTitlesCount].is_GameCube = false;

        setTitleNameBasedDirName(&titles[wiiuSysTitlesCount]);

        wiiuSysTitlesCount++;

        if (wiiuSysTitlesCount == 1 || wiiuSysTitlesCount % 3 == 0) {
            DrawUtils::beginDraw();
            DrawUtils::clear(COLOR_BLACK);
            StartupUtils::disclaimer();
            DrawUtils::drawTGA(300, 160, 1, icon_tga);
            DrawUtils::setFontColor(COLOR_TEXT);
            Console::consolePrintPosAligned(10, 0, 1, _("Loaded %i Wii U titles."), wiiuTitlesCount);
            Console::consolePrintPosAligned(11, 0, 1, _("Loaded %i Wii titles."), vWiiTitlesCount);
            Console::consolePrintPosAligned(12, 0, 1, _("Loaded %i Wii U Sys titles."), wiiuSysTitlesCount);
            DrawUtils::endDraw();
        }
    }

    free(savesl);
    free(saves);
    free(tList);

#ifdef STRESS
    for (int i = wiiuSysTitlesCount; i < MAXTITLES; i++) {
        titles[i].highID = titles[i - wiiuSysTitlesCount].highID;
        titles[i].lowID = titles[i - wiiuSysTitlesCount].lowID + i / wiiuSysTitlesCount;
        titles[i].vWiiLowID = 0;
        titles[i].is_Wii = titles[i - wiiuSysTitlesCount].is_Wii;
        titles[i].isTitleOnUSB = titles[i - wiiuSysTitlesCount].isTitleOnUSB;
        titles[i].isTitleDupe = titles[i - wiiuSysTitlesCount].isTitleDupe;
        titles[i].listID = titles[i - wiiuSysTitlesCount].listID;
        titles[i].indexID = titles[i - wiiuSysTitlesCount].indexID;
        titles[i].dupeID = titles[i - wiiuSysTitlesCount].dupeID;
        titles[i].noFwImg = titles[i - wiiuSysTitlesCount].noFwImg;
        titles[i].saveInit = titles[i - wiiuSysTitlesCount].saveInit;
        sprintf(titles[i].shortName, "%s", titles[i - wiiuSysTitlesCount].shortName);
        sprintf(titles[i].longName, "%s", titles[i - wiiuSysTitlesCount].longName);
        sprintf(titles[i].productCode, "%s", titles[i - wiiuSysTitlesCount].productCode);
        titles[i].accountSaveSize = titles[i - wiiuSysTitlesCount].accountSaveSize;
        titles[i].groupID = titles[i - wiiuSysTitlesCount].groupID;

        if (titles[i - wiiuSysTitlesCount].iconBuf != nullptr) {
            int tgaSize = 4 * tgaGetWidth(titles[i - wiiuSysTitlesCount].iconBuf) *
                          tgaGetHeight(titles[i - wiiuSysTitlesCount].iconBuf);
            titles[i].iconBuf = (uint8_t *) malloc(tgaSize);
            memcpy(titles[i].iconBuf, titles[i - wiiuSysTitlesCount].iconBuf, tgaSize);
        } else {
            titles[i].iconBuf = nullptr;
        }
    }
    wiiuSysTitlesCount = std::max(wiiuSysTitlesCount, MAXTITLES);
#endif

    return titles;
}


void TitleUtils::unloadTitles(Title *titles, int count) {
    for (int i = 0; i < count; i++)
        if (titles[i].iconBuf != nullptr)
            free(titles[i].iconBuf);
    if (titles != nullptr)
        free(titles);
}

int32_t TitleUtils::loadTitleIcon(Title *title) {
    uint32_t highID = title->highID;
    uint32_t lowID = title->lowID;
    bool isUSB = title->isTitleOnUSB;
    bool isWii = title->is_Wii;
    std::string path;

    if (isWii) {
        if (title->saveInit) {
            path = StringUtils::stringFormat("storage_slcc01:/title/%08x/%08x/data/banner.bin", highID, lowID);
            return FSUtils::loadFilePart(path.c_str(), 0xA0, 24576, &title->iconBuf);
        }
    } else {
        if (title->saveInit)
            path = StringUtils::stringFormat("%s/usr/save/%08x/%08x/meta/iconTex.tga", isUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:", highID, lowID);
        else
            path = StringUtils::stringFormat("%s/%s/title/%08x/%08x/meta/iconTex.tga", isUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:", title->is_WiiUSysTitle ? "sys" : "usr", highID, title->applicationID());

        return FSUtils::loadFile(path.c_str(), &title->iconBuf);
    }
    return -23;
}

#define FILENAME_BUFF_SIZE 256
#define ID_STR_BUFF_SIZE   21

void TitleUtils::setTitleNameBasedDirName(Title *title) {

    std::string shortName(title->shortName);
    std::string titleNameBasedDirName{};

    Escape::convertToFAT32ASCIICompliant(shortName, titleNameBasedDirName);

    strncpy(title->titleNameBasedDirName, titleNameBasedDirName.c_str(), FILENAME_BUFF_SIZE - 1);
    title->titleNameBasedDirName[FILENAME_BUFF_SIZE - 1] = '\0';

    char idstr[ID_STR_BUFF_SIZE];
    sprintf(idstr, " [%08x-%08x]", title->highID, title->lowID);
    int insert_point = std::min((int) strlen(title->titleNameBasedDirName), FILENAME_BUFF_SIZE - ID_STR_BUFF_SIZE);
    strcpy(&(title->titleNameBasedDirName[insert_point]), idstr);
}

void TitleUtils::reset_backup_state(Title *titles, int title_count) {
    for (int i = 0; i < title_count; i++) {
        titles[i].currentDataSource.batchBackupState = NOT_TRIED;
    }
}

/// @brief Minimal checks to verify that iconBuf contains a compliant TGA file.
/// @param title
/// @return
bool TitleUtils::verifyWiiUIconFormat(Title *title) {

    // Header checks: uncompressed rgbm width & height = 128, depth = 32
    if (title->iconBuf[0x02] == 2 &&
        title->iconBuf[0x0c] == 0x80 && title->iconBuf[0x0d] == 0 &&
        title->iconBuf[0x0e] == 0x80 && title->iconBuf[0x0f] == 0 &&
        title->iconBuf[0x10] == 0x20)
        return true;
    else
        return false;
}

/**
 * @brief An inject contains the TMD of its Wii game, and its title id is at 0x18c. It is the folder where the game will create the savedata
 *
 * @return false if there is no TMD, or the title id is not the one of this inject or not one that savemii can manage
 */
bool TitleUtils::get_vWiiHighId_from_rvlt_tmd(Title *title) {

    const std::string path = StringUtils::stringFormat("%s/usr/title/%08x/%08x/code/rvlt.tmd", title->isTitleOnUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:",
                                                       title->highID, title->lowID);
    uint8_t *id = nullptr;
    if (FSUtils::loadFilePart(path.c_str(), 0x18c, 8, &id) != 8)
        return false;

    const uint32_t highID = (uint32_t) id[0] << 24 | id[1] << 16 | id[2] << 8 | id[3];
    const uint32_t lowID = (uint32_t) id[4] << 24 | id[5] << 16 | id[6] << 8 | id[7];
    free(id);

    if (lowID != title->vWiiLowID || (highID != 0x00010000 && highID != 0x00010001 && highID != 0x00010004))
        return false;

    title->vWiiHighID = highID;
    return true;
}

/**
 * @brief for uninstalled or uninstalled+uninitialized titles, guess vWii highId from lowId, using info from https://wiibrew.org/wiki/Title_database. Assumes the inject is neither System title nor DLC.
 * 
 * @return true if match specific case
 * @return false if the title is other than channel/disc/download, but marked as download channel.
 */
bool TitleUtils::guess_vWiiHighId_for_injects(Title *title) {

    const uint32_t games_with_game_channels[4] = {0x52464e, 0x524650, 0x524d43, 0x524757};

    uint32_t lowID_noregion = title->vWiiLowID >> 8;
    // check if is one of Wii Fit, Wii Fit+, Mario Kart or Rabbids
    for (uint32_t lowID_test : games_with_game_channels) {
        if (lowID_noregion == lowID_test) {
            title->vWiiHighID = 0x00010004;
            return true;
        }
    }

    switch (title->vWiiInjectProductCode[0]) {
        case 'R':                           // old-wii disc-based
        case 'S':                           // new-wii disc-based
        case 'G':                           // gamecube
        case 'D':                           // gamecube: ocarina of time master quest and some promotional multigame demo disks
        case 'P':                           // It could also be a TurboGrafx-16, but if we are here, no content has been found in 0x00010001, so it should be a GC disc
            title->vWiiHighID = 0x00010000; //  Disc-based Game
            return true;
            break;
        default:
            // We won't check for highIds belonging to system, DLCs ... if we have not already identified, we let it with vWiiHighId 0, Savemii will not manage it
            return false;
            break;
    }
}

/**
 * @brief For vWii titles: if banner.bin is not found in NAND, savemii does not knows the title name and cannot find any previous backup for the tite. Here we infere the title name from savemiiMeta.json info or from the folder name 
 * 
 * @param titles 
 * @return true 
 * @return false 
 */
bool TitleUtils::guess_uninitialized_vwii_title_name_from_backup(Title *titles, int titles_count) {

    for (int i = 0; i < titles_count; i++) {
        if (!titles[i].shortName_from_title_data) {
            DIR *dir = opendir(backupPath);
            if (dir != nullptr) {
                struct dirent *data;
                while ((data = readdir(dir)) != nullptr) {
                    if (strcmp(data->d_name, ".") == 0 ||
                        strcmp(data->d_name, "..") == 0 ||
                        !(data->d_type & DT_DIR) ||
                        strlen(data->d_name) < 16) // at least, a valid savedata backup folder should contain highid & lowid
                        continue;

                    char high_id[9];
                    char low_id[9];

                    sprintf(high_id, "%08x", titles[i].highID);
                    sprintf(low_id, "%08x", titles[i].lowID);

                    if (strstr(data->d_name, low_id) != nullptr)
                        if (strstr(data->d_name, high_id) != nullptr) {
                            // maybe it has a savemiMeta.json we can use to get the title name
                            std::string shortName{};
                            std::string savemii_json = std::string(backupPath) + "/" + data->d_name + "/0";
                            Metadata *metadataObj = new Metadata(savemii_json);
                            if (metadataObj->read()) {
                                shortName.assign(metadataObj->getShortName());
                            }
                            delete metadataObj;

                            if (shortName.size() > 0) { // if the name was found in savemiiMeta.json, we are done
                                strncpy(titles[i].shortName, shortName.c_str(), sizeof(titles[i].shortName));
                                setTitleNameBasedDirName(&titles[i]);
                                break;
                            } else {                            // not so bad: use folder as titlename. non-ascci chars has been escaped, but it's ok to identify in this session its backup folder.
                                if (strlen(data->d_name) == 16) // ignore < 1.7.0 saves ... we don't need the title name for identifying them
                                    continue;
                                std::string title_folder_name{data->d_name};
                                size_t open_bracket = title_folder_name.find_last_of('['); // >=1.7.0 can contain name in folder
                                if (open_bracket != std::string::npos && open_bracket > 0) {
                                    shortName = title_folder_name.substr(0, --open_bracket);
                                    if (shortName.size() > 0) { // if the name was found in savemiiMeta.json, we are done
                                        strncpy(titles[i].shortName, shortName.c_str(), sizeof(titles[i].shortName));
                                        setTitleNameBasedDirName(&titles[i]);
                                        break;
                                    }
                                } else {
                                    break; // we have failed ...
                                }
                            }
                        }
                }
            } else {
                Console::showMessage(ERROR_SHOW, _("Error opening dir %s: %s"), backupPath, strerror(errno));
                return false;
            }
            closedir(dir);
        }
    }

    return true;
}

/**
 * @brief Get the vwii title name name from banner.bin, return true if name found, false otherwise 
 * 
 * @param banner_path 
 * @param title_name 
 * @return true name found, title_name contains it
 * @return false name not found, title_name unmodified 
 */
bool TitleUtils::get_vwii_title_name(const std::string &banner_path, std::string &title_name) {
    bool RC = false;

    FILE *file = fopen(banner_path.c_str(), "rb");
    if (file == nullptr) {
        return false;
    }

    if (fseek(file, 0x20, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }

    uint16_t bnrBuf[32] = {0};
    size_t bytesRead = fread(bnrBuf, sizeof(uint16_t), 32, file);
    fclose(file);

    if (bytesRead == 0) {
        return false;
    }

    std::string resultName;
    resultName.reserve(96);

    for (int j = 0; j < 32; j++) {
        uint16_t ch = bnrBuf[j];
        if (ch == 0) break;

        if (ch < 0x80) {
            resultName.push_back(static_cast<char>(ch));
        } else if ((ch & 0xF000) > 0) {
            resultName.push_back(static_cast<char>(0xE0 | ((ch & 0xF000) >> 12)));
            resultName.push_back(static_cast<char>(0x80 | ((ch & 0xFC0) >> 6)));
            resultName.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else if (ch < 0x400) {
            resultName.push_back(static_cast<char>(0xC0 | ((ch & 0x3C0) >> 6)));
            resultName.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else {
            resultName.push_back(static_cast<char>(0xD0 | ((ch & 0x3C0) >> 6)));
            resultName.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }

    if (!resultName.empty()) {
        title_name = std::move(resultName);
        RC = true;
    }

    return RC;
}


/**
 * @brief Get the wiiu title name from a metasave.xml, return true if name found, false otherwise 
 * 
 * @param path 
 * @param title_name 
 * @return true name found, title_name contains it
 * @return false name not found, title_name unmodified
 */
bool TitleUtils::get_wiiu_title_name(const std::string &path, std::string &title_name) {
    bool RC = false;
    char *xmlBuf = nullptr;

    if (FSUtils::loadFile(path.c_str(), reinterpret_cast<uint8_t **>(&xmlBuf)) > 0 && xmlBuf != nullptr) {
        const char *v = xmlValue(xmlBuf, "shortname_en");

        if (v == nullptr || strcspn(v, "<") == 0) {
            v = xmlValue(xmlBuf, "shortname_ja");
        }

        if (v != nullptr) {
            std::string raw_value(v);

            size_t n = raw_value.find('<');
            if (n != std::string::npos) {
                raw_value = raw_value.substr(0, n);
            }

            title_name = StringUtils::decodeXMLEscapeLine(raw_value);
            RC = true;
        }

        free(xmlBuf);
    }

    return RC;
}

 /**
  * @brief Simpler load icon function to be used in populate_exportset_content
  * 
  * @param icon_path 
  * @param iconBuf 
  * @param isWii 
  * @return int32_t 
  */
 int32_t TitleUtils::loadTitleIcon(const std::string &icon_path, std::vector<uint8_t> &iconBuf, bool isWii) {
    if (FSUtils::checkEntry(icon_path.c_str()) != 1) {
        return -23;
    }

    if (isWii) {
        return FSUtils::loadFilePart(icon_path.c_str(), 0xA0, 24576, iconBuf);
    }
    
    return FSUtils::loadFile(icon_path.c_str(), iconBuf);
}