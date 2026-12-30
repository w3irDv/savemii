#include "ApplicationState.h"
#include "utils/CustomTypes.h"
#include <Metadata.h>
#include <algorithm>
#include <coreinit/debug.h>
#include <cstdint>
#include <cstring>
#include <menu/BackupSetContentListState.h>
#include <menu/TitleTaskState.h>
#include <savemng.h>
#include <sys/dirent.h>
#include <utils/Colors.h>
#include <utils/ConsoleUtils.h>
#include <utils/DrawUtils.h>
#include <utils/InputUtils.h>
#include <utils/LanguageUtils.h>
#include <utils/StringUtils.h>
#include <utils/TitleUtils.h>

#define MAX_TITLE_SHOW    9
#define MAX_WINDOW_SCROLL 6


BackupSetContentListState::BackupSetContentListState(std::string &bs_path, eBackupLayout backup_layout) : bs_path(bs_path), backup_layout(backup_layout) {

    switch (backup_layout) {
        case EMULATOR:
            populate_exportset_content();
            break;
        default:
            populate_backupset_content();
            break;
    }

    backupset_content_size = (int) backupset_content.size(); // always in sync with the vector

    size_t slash = bs_path.find_last_of('/');
    bs_name = (slash == std::string::npos) ? bs_path : bs_path.substr(slash);
}

void BackupSetContentListState::render() {
    if (this->state == STATE_DO_SUBSTATE) {
        if (this->subState == nullptr) {
            OSFatal("SubState was null");
        }
        this->subState->render();
        return;
    }
    if (this->state == STATE_BACKUPSET_CONTENT_LIST) {

        if (backupset_content_size == 0) {
            DrawUtils::endDraw();
            Console::showMessage(ERROR_SHOW, _("Backup set is empty"));
            DrawUtils::beginDraw();
            DrawUtils::setRedraw(true);
            return;
        }

        DrawUtils::setFontColor(COLOR_INFO);
        Console::consolePrintPosAligned(0, 4, 1, _("BackupSet Content"));
        DrawUtils::setFontColor(COLOR_INFO_AT_CURSOR);
        Console::consolePrintPosAligned(0, 4, 2, _("%s"), bs_name.c_str());


        DrawUtils::setFontColor(COLOR_TEXT);
        for (int i = 0; i < MAX_TITLE_SHOW; i++) {
            if (i + this->scroll < 0 || i + this->scroll >= backupset_content_size)
                break;

            auto &item = backupset_content.at(i + this->scroll);
            bool isFailed = (item.backup_health != BACKUP_OK);
            const char *failTag = isFailed ? _(" [Backup Failed]") : "";

            DrawUtils::setFontColorByCursor(COLOR_LIST, COLOR_LIST_AT_CURSOR, cursorPos, i);
            if (isFailed)
                DrawUtils::setFontColorByCursor(COLOR_LIST_DANGER, COLOR_LIST_DANGER_AT_CURSOR, cursorPos, i);

            if (item.installed) {
                std::string item_str = StringUtils::stringFormat(_("    %s [Installed]"), item.title->shortName);
                Console::consolePrintPos(M_OFF, i + 2, "%s%s", item_str.c_str(), failTag);
                if (item.title->iconBuf != nullptr) {
                    if (item.title->is_Wii) {
                        DrawUtils::drawRGB5A3((M_OFF + X_OFFSET - 2) * 12 + 3, (i + 3) * 24 + 3 + 6, 0.25,
                                              item.title->iconBuf);
                    } else {
                        DrawUtils::drawTGA((M_OFF + X_OFFSET) * 12 + 4, (i + 3) * 24 + 4, 0.18, item.title->iconBuf);
                    }
                }
            } else {
                if (!isFailed)
                    DrawUtils::setFontColorByCursor(COLOR_LIST_SKIPPED, COLOR_LIST_SKIPPED_AT_CURSOR, cursorPos, i);
                Console::consolePrintPos(M_OFF, i + 2, "    %s%s", item.uninstalled_title_name.c_str(), failTag);
                if (!item.uninstalled_iconBuf.empty()) {
                    if (item.uninstalled_isWii) {
                        DrawUtils::drawRGB5A3((M_OFF + X_OFFSET - 2) * 12 + 3, (i + 3) * 24 + 3 + 6, 0.25, item.uninstalled_iconBuf.data());
                    } else {
                        DrawUtils::drawTGA((M_OFF + X_OFFSET) * 12 + 4, (i + 3) * 24 + 4, 0.18, item.uninstalled_iconBuf.data());
                    }
                }
            }
        }

        auto &item_at_cursor = backupset_content.at(cursorPos + this->scroll);

        if (item_at_cursor.installed) {
            DrawUtils::setFontColor(item_at_cursor.backup_health != BACKUP_OK ? COLOR_LIST_DANGER_AT_CURSOR : COLOR_INFO);
            Console::consolePrintPosAutoFormat(M_OFF, MAX_TITLE_SHOW + 3, 50 * 12, NARROW_LINE_SPACE, "[%d] %s", cursorPos + this->scroll + 1, item_at_cursor.title_folder_name.c_str());
            Console::consolePrintPos(M_OFF + 2, MAX_TITLE_SHOW + 5, "%s  [%s]",
                                     item_at_cursor.title->productCode,
                                     item_at_cursor.title->is_Wii ? "vWii" : (item_at_cursor.title->is_WiiUSysTitle ? "Wii U System Title" : (item_at_cursor.title->is_GameCube ? "GC inject" : (item_at_cursor.title->is_Inject ? "Inject" : "Wii U"))));

            if (item_at_cursor.title->iconBuf != nullptr) {
                if (item_at_cursor.title->is_Wii) {
                    DrawUtils::drawRGB5A3(615, 348, 1, item_at_cursor.title->iconBuf);
                } else {
                    DrawUtils::drawTGA(678, 284, 1, item_at_cursor.title->iconBuf);
                }
            }
        } else {
            DrawUtils::setFontColor(item_at_cursor.backup_health != BACKUP_OK ? COLOR_LIST_DANGER_AT_CURSOR : COLOR_INFO);
            Console::consolePrintPosAutoFormat(M_OFF, MAX_TITLE_SHOW + 3, 50 * 12, NARROW_LINE_SPACE, _("[%d] %s"),
                                               cursorPos + this->scroll + 1, item_at_cursor.title_folder_name.c_str());
            if (!item_at_cursor.uninstalled_iconBuf.empty()) {
                if (item_at_cursor.uninstalled_isWii) {
                    DrawUtils::drawRGB5A3(615, 348, 1, item_at_cursor.uninstalled_iconBuf.data());
                } else {
                    DrawUtils::drawTGA(678, 284, 1, item_at_cursor.uninstalled_iconBuf.data());
                }
            }
        }

        DrawUtils::setFontColor(COLOR_TEXT);
        Console::consolePrintPos(-3, 2 + cursorPos, "\u2192");
        Console::consolePrintPosAligned(17, 4, 2, _("\\ue085\\ue07e\\ue086: Paging   \\ue001: Back"));
    }
}

ApplicationState::eSubState BackupSetContentListState::update(Input *input) {
    if (this->state == STATE_BACKUPSET_CONTENT_LIST) {
        if (input->get(ButtonState::TRIGGER, Button::B) || backupset_content_size == 0)
            return SUBSTATE_RETURN;
        if (input->get(ButtonState::TRIGGER, Button::DOWN) || input->get(ButtonState::REPEAT, Button::DOWN)) {
            moveDown();
        } else if (input->get(ButtonState::TRIGGER, Button::UP) || input->get(ButtonState::REPEAT, Button::UP)) {
            moveUp();
        } else if (input->get(ButtonState::TRIGGER, Button::RIGHT) || input->get(ButtonState::REPEAT, Button::RIGHT) || input->get(ButtonState::TRIGGER, Button::ZR) || input->get(ButtonState::REPEAT, Button::ZR)) {
            moveDown(MAX_TITLE_SHOW / 2 - 1, false);
        } else if (input->get(ButtonState::TRIGGER, Button::LEFT) || input->get(ButtonState::REPEAT, Button::LEFT) || input->get(ButtonState::TRIGGER, Button::ZL) || input->get(ButtonState::REPEAT, Button::ZL)) {
            moveUp(MAX_TITLE_SHOW / 2 - 1, false);
        }
    } else if (this->state == STATE_DO_SUBSTATE) {
        auto retSubState = this->subState->update(input);
        if (retSubState == SUBSTATE_RUNNING) {
            // keep running.
            return SUBSTATE_RUNNING;
        } else if (retSubState == SUBSTATE_RETURN) {
            this->subState.reset();
            this->state = STATE_BACKUPSET_CONTENT_LIST;
        }
    }
    return SUBSTATE_RUNNING;
}

void BackupSetContentListState::moveDown(unsigned amount, bool wrap) {
    while (amount--) {
        if (backupset_content_size <= MAX_TITLE_SHOW) {
            if (wrap)
                cursorPos = (cursorPos + 1) % backupset_content_size;
            else
                cursorPos = std::min(cursorPos + 1, backupset_content_size - 1);
        } else if (cursorPos < MAX_WINDOW_SCROLL)
            cursorPos++;
        else if (((cursorPos + scroll + 1) % backupset_content_size) != 0)
            scroll++;
        else if (wrap)
            cursorPos = scroll = 0;
    }
}

void BackupSetContentListState::moveUp(unsigned amount, bool wrap) {
    while (amount--) {
        if (scroll > 0)
            cursorPos -= (cursorPos > MAX_WINDOW_SCROLL) ? 1 : 0 * (scroll--);
        else if (cursorPos > 0)
            cursorPos--;
        else {
            // cursorPos == 0
            if (!wrap)
                return;
            if (backupset_content_size > MAX_TITLE_SHOW)
                scroll = backupset_content_size - (cursorPos = MAX_WINDOW_SCROLL) - 1;
            else
                cursorPos = backupset_content_size - 1;
        }
    }
}

/**
 * @brief read backupSet dir content and check if the titles are installed or not. For installed titles, add a pointer to the tittle struct and use from there. For uninstalled titles, use name from savemiiMeta.json if found, or infer from the folder is possible. 
 * 
 * @return true 
 * @return false 
 */
bool BackupSetContentListState::populate_backupset_content() {

    DIR *dir = opendir(bs_path.c_str());
    if (dir != nullptr) {
        struct dirent *data;
        while ((data = readdir(dir)) != nullptr) {
            if (strcmp(data->d_name, ".") == 0 ||
                strcmp(data->d_name, "..") == 0 ||
                !(data->d_type & DT_DIR) ||
                strcmp(data->d_name, "mii_db_checkpoint") == 0 ||
                strlen(data->d_name) < 16) // at least, a valid savedata backup folder should contain highid & lowid
                continue;

            std::string folder_name{data->d_name};
            bs_item bs = {.title_folder_name = folder_name};
            bs.uninstalled_title_name.assign(_("< no savedata >")); // default: title is not installed.
            backupset_content.push_back(bs);
        }
    } else {
        Console::showMessage(ERROR_SHOW, _("Error opening dir %s: %s"), bs_path.c_str(), strerror(errno));
        return false;
    }
    closedir(dir);

    for (bs_item &item : backupset_content) {
        uint32_t highID = 0;
        uint32_t lowID = 0;
        std::string shortName{};

        // Infer high/lowid from folder name. If not possible, savedata cannot be read by savemii, so they will appear as "no savedata"
        char high_id[9] = {0};
        char low_id[9] = {0};
        if ((strlen(item.title_folder_name.c_str()) > 16)) { // maybe >= 1.7.0 version
            size_t open_bracket = item.title_folder_name.find_last_of('[');

            if (open_bracket != std::string::npos) {
                item.uninstalled_title_name = item.title_folder_name.substr(0, open_bracket);
                std::string high_id_str = item.title_folder_name.substr(open_bracket + 1, 8);
                if (high_id_str.size() != 8)
                    continue;
                strncpy(high_id, high_id_str.c_str(), 8);
                high_id[8] = 0;
            }
            size_t last_hyphen = item.title_folder_name.find_last_of('-');
            if (last_hyphen != std::string::npos) {
                std::string low_id_str = item.title_folder_name.substr(last_hyphen + 1, 8);
                if (low_id_str.size() != 8)
                    continue;
                strncpy(low_id, low_id_str.c_str(), 8);
                low_id[8] = 0;
            }
        } else if (strlen(item.title_folder_name.c_str()) == 16) { // < 1.7.0 version ?
            strncpy(high_id, item.title_folder_name.c_str(), 8);
            high_id[8] = 0;
            strncpy(low_id, item.title_folder_name.c_str() + 8, 8);
            low_id[8] = 0;
        }

        if (str2uint(highID, high_id, 16) != SUCCESS)
            continue;
        if (str2uint(lowID, low_id, 16) != SUCCESS)
            continue;

        if (lowID == 0 || highID == 0) // just in case
            continue;

        // check if the title is installed.
        Title *titles = 0;
        int titles_count = 0;
        bool isWii = false;
        switch (highID) {
            case 0x00050000:
            case 0x00050002:
                titles = TitleUtils::wiiutitles;
                titles_count = TitleUtils::wiiuTitlesCount;
                break;
            case 0x00050010:
            case 0x00050030:
                titles = TitleUtils::wiiusystitles;
                titles_count = TitleUtils::wiiuSysTitlesCount;
                break;
            case 0x00010000:
            case 0x00010001:
            case 0x00010004:
                titles = TitleUtils::wiititles;
                titles_count = TitleUtils::vWiiTitlesCount;
                isWii = true;
                break;
            default:
                continue;
                break;
        }

        for (int i = 0; i < titles_count; i++) {
            if (titles[i].lowID == lowID) {
                if (titles[i].highID == highID) { // installed title, we will use title and icon from memory
                    item.installed = true;
                    item.title = &titles[i];
                    break;
                }
            }
        }

        // A title in USB and NAND has a slot for each one
        const std::string title_path = bs_path + "/" + item.title_folder_name;
        if (DIR *slots = opendir(title_path.c_str())) {
            while (struct dirent *data = readdir(slots)) {
                uint32_t slot = 0;
                if ((data->d_type & DT_DIR) == 0 || str2uint(slot, data->d_name, 10) != SUCCESS)
                    continue;
                Metadata metadataObj(title_path + "/" + data->d_name);
                if (!metadataObj.read())
                    continue;
                if (metadataObj.getBackupHealth() != BACKUP_OK)
                    item.backup_health = metadataObj.getBackupHealth();
                // maybe it has a savemiMeta.json we can use to get the title name
                if (shortName.empty())
                    shortName.assign(metadataObj.getShortName());
            }
            closedir(slots);
        }

        if (item.installed == false) {
            item.uninstalled_isWii = isWii;
            if (shortName.size() > 0) { // if the name was found in savemiiMeta.json , its better to use it because it contains original utf8 chars that were trasnlated to _ in the folder name
                item.uninstalled_title_name = shortName;
            } else {
                size_t open_bracket = item.title_folder_name.find_last_of('['); // >=1.7.0 can contain name in folder
                if (open_bracket != std::string::npos)
                    item.uninstalled_title_name = item.title_folder_name.substr(0, open_bracket);
                else
                    item.uninstalled_title_name = item.title_folder_name;
            }
        }
    }

    return true;
}

bool BackupSetContentListState::populate_exportset_content() {

    DIR *dir = opendir(bs_path.c_str());
    if (dir != nullptr) {
        struct dirent *data;
        while ((data = readdir(dir)) != nullptr) {
            if (strcmp(data->d_name, ".") == 0 ||
                strcmp(data->d_name, "..") == 0 ||
                !(data->d_type & DT_DIR) ||
                strcmp(data->d_name, "mii_db_checkpoint") == 0 ||
                strlen(data->d_name) != 8) // it must be a highid
                continue;

            uint32_t highID = 0;
            if (str2uint(highID, data->d_name, 16) != SUCCESS) // assume "true" highID
                continue;

            std::string high_id{data->d_name};

            std::string title_folder = bs_path + "/" + data->d_name;
            DIR *tdir = opendir(title_folder.c_str());
            if (tdir != nullptr) {
                struct dirent *tdata;
                while ((tdata = readdir(tdir)) != nullptr) {

                    if (strcmp(tdata->d_name, ".") == 0 ||
                        strcmp(tdata->d_name, "..") == 0 ||
                        !(tdata->d_type & DT_DIR) ||
                        strcmp(tdata->d_name, "mii_db_checkpoint") == 0 ||
                        strlen(tdata->d_name) != 8) // it must be a lowID
                        continue;

                    uint32_t lowID = 0;
                    if (str2uint(lowID, tdata->d_name, 16) != SUCCESS) // assume "true" lowID
                        continue;

                    std::string low_id{tdata->d_name};
                    bs_item bs = {.title_folder_name = high_id + "/" + low_id};
                    bs.uninstalled_title_name.assign(_("< no savedata >")); // default: title is not installed.

                    if (lowID == 0 || highID == 0) // just in case
                        continue;

                    // check if the title is installed.
                    Title *titles = 0;
                    int titles_count = 0;
                    bool isWii = false;
                    bool isWiiUSysTitle = false;
                    bool isWiiUTitle = false;
                    switch (highID) {
                        case 0x00050000:
                        case 0x00050002:
                            titles = TitleUtils::wiiutitles;
                            titles_count = TitleUtils::wiiuTitlesCount;
                            isWiiUTitle = true;
                            break;
                        case 0x00050010:
                        case 0x00050030:
                            titles = TitleUtils::wiiusystitles;
                            titles_count = TitleUtils::wiiuSysTitlesCount;
                            isWiiUSysTitle = true;
                            break;
                        case 0x00010000:
                        case 0x00010001:
                        case 0x00010004:
                            titles = TitleUtils::wiititles;
                            titles_count = TitleUtils::vWiiTitlesCount;
                            isWii = true;
                            break;
                        default:
                            continue;
                            break;
                    }


                    for (int i = 0; i < titles_count; i++) {
                        if (titles[i].lowID == lowID) {
                            if (titles[i].highID == highID) { // installed title, we will use title and icon from memory
                                bs.installed = true;
                                bs.title = &titles[i];
                                break;
                            }
                        }
                    }

                    if (bs.installed == false) { // not installed, let's try meta or banner
                        std::string title_name = high_id + "-" + low_id;
                        std::string icon_path{};
                        if (isWiiUTitle || isWiiUSysTitle) {
                            const std::string metaSavePath = StringUtils::stringFormat("%s/%08x/%08x/meta/meta.xml", bs_path.c_str(), highID, lowID);
                            TitleUtils::get_wiiu_title_name(metaSavePath, title_name);
                            icon_path = StringUtils::stringFormat("%s/%08x/%08x/meta/iconTex.tga", bs_path.c_str(), highID, lowID);
                        } else {
                            std::string banner_path = StringUtils::stringFormat("%s/%08x/%08x/data/banner.bin", bs_path.c_str(), highID, lowID);
                            TitleUtils::get_vwii_title_name(banner_path, title_name);
                            icon_path = std::move(banner_path);
                        }
                        bs.uninstalled_title_name = std::move(title_name);
                        bs.uninstalled_isWii = isWii;

                        TitleUtils::loadTitleIcon(icon_path, bs.uninstalled_iconBuf, isWii);
                    }

                    backupset_content.push_back(std::move(bs));
                }
            } else {
                Console::showMessage(ERROR_SHOW, _("Error opening dir %s: %s"), title_folder.c_str(), strerror(errno));
                closedir(dir);
                return false;
            }
            closedir(tdir);
        }
    } else {
        Console::showMessage(ERROR_SHOW, _("Error opening dir %s: %s"), bs_path.c_str(), strerror(errno));
        return false;
    }
    closedir(dir);

    return true;
}