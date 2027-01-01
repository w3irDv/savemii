#include "ApplicationState.h"
#include "utils/CustomTypes.h"
#include <BackupSetList.h>
#include <cfg/ExcludesCfg.h>
#include <cfg/GlobalCfg.h>
#include <coreinit/debug.h>
#include <cstring>
#include <menu/BatchJobTitleSelectState.h>
#include <menu/TitleTaskState.h>
#include <savemng.h>
#include <utils/AccountUtils.h>
#include <utils/Colors.h>
#include <utils/ConsoleUtils.h>
#include <utils/InputUtils.h>
#include <utils/LanguageUtils.h>
#include <utils/SaveSpace.h>
#include <utils/StringUtils.h>

//#define DEBUG
#ifdef DEBUG
#include <whb/log.h>
#include <whb/log_udp.h>
#endif

//#define TESTSAVEINIT
#ifdef TESTSAVEINIT
bool testForceSaveInitFalse = true
#endif

#define MAX_TITLE_SHOW    14
#define MAX_WINDOW_SCROLL 6


        BatchJobTitleSelectState::BatchJobTitleSelectState(int source_user, int wiiu_user, bool common, bool wipeBeforeRestore, bool fullBackup,
                                                           Title *titles, int titlesCount, eTitleType titleType, eJobType jobType) : source_user(source_user),
     wiiu_user(wiiu_user),
     common(common),
     wipeBeforeRestore(wipeBeforeRestore),
     fullBackup(fullBackup),
     titles(titles),
     titlesCount(titlesCount),
     titleType(titleType),
     jobType(jobType),
     working_backupset_list(jobType == CEMU_DOLPHIN_EXPORT ? BackupSetList::currentExportSetList : BackupSetList::currentBackupSetList) {
    // from batchRestore to batch* -> restore variables refer to the task performed, and backup to the source data, wether in SD or NAND or USB
    // All this should be renamed in a neutral way.

    c2t.clear();
    // from the subset of titles with data in source storage  (sd=backup, nand/udb), filter out the ones without the specified user info
    for (int i = 0; i < this->titlesCount; i++) {
        this->titles[i].currentDataSource.candidateToBeProcessed = false;
        this->titles[i].currentDataSource.selectedToBeProcessed = false;
        this->titles[i].currentDataSource.selectedForBackup = false;
        this->titles[i].currentDataSource.hasProfileSavedata = false;
        this->titles[i].currentDataSource.hasCommonSavedata = false;
        this->titles[i].currentDataSource.batchJobState = NOT_TRIED;
        this->titles[i].currentDataSource.batchBackupState = NOT_TRIED;
        // for PROFILE_TO_PROFILE and WIPE_SAVEDATA, it's true if there is savedata for the source user
        // for RESTORE , true if the backupSet contains savedata for the title
        // can be common or profile
        if (this->titles[i].currentDataSource.hasSavedata == false)
            continue;
        if (strcmp(this->titles[i].shortName, "DONT TOUCH ME") == 0)
            continue;
        if (this->titles[i].badMetadata)
            continue;
        if (this->titles[i].is_GameCube)
            continue;

        bool isWii = titles[i].is_Wii || titles[i].noFwImg;

        std::string srcPath;
        std::string path;

        switch (jobType) {
            case RESTORE:
                srcPath = getDynamicBackupPath(&this->titles[i], 0);
                break;
            case WIPE_PROFILE:
            case PROFILE_TO_PROFILE:
            case MOVE_PROFILE:
            case COPY_FROM_NAND_TO_USB:
            case COPY_FROM_USB_TO_NAND:
                path = (isWii ? "storage_slcc01:/title" : (this->titles[i].isTitleOnUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save"));
                srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), this->titles[i].highID, this->titles[i].lowID, isWii ? "data" : "user");
                break;
            default:;
        }

        if (!isWii) {
            auto hasData = [this](const std::string &path) { return this->jobType == WIPE_PROFILE ? !FSUtils::folderEmpty(path.c_str()) : FSUtils::hasSavedataFiles(path); };

            if (source_user > -1) {
                std::string usersavePath = srcPath + "/" + AccountUtils::getVolAcc()[source_user].persistentID;

                if (hasData(usersavePath))
                    this->titles[i].currentDataSource.hasProfileSavedata = true;
            }

            if (source_user != -1) {
                std::string commonSavePath = srcPath + "/common";
                if (hasData(commonSavePath))
                    this->titles[i].currentDataSource.hasCommonSavedata = true;
            }

            if (source_user == -2)
                if (!this->titles[i].currentDataSource.hasCommonSavedata)
                    continue;

            if (source_user > -1)
                if (!this->titles[i].currentDataSource.hasProfileSavedata)
                    continue;

            this->titles[i].currentDataSource.candidateToBeProcessed = true; // backup has enough data to try restore, for user=-1, because hasSavedata is true
            this->titles[i].currentDataSource.selectedToBeProcessed = true;  // from candidates list, user can select/deselest at wish
#ifdef TESTSAVEINIT
            if (testForceSaveInitFalse) { // first title will have fake false saveinit
                this->titles[i].saveInit = false;
                testForceSaveInitFalse = false;
            }
#endif
            /*
            if ((this->titles[i].noFwImg && ! isWii) || (!this->titles[i].saveInit && isWii))
                this->titles[i].currentDataSource.selectedToBeProcessed = false; // we discourage a restore to injects or uninit wii titles
            */
        } else {
            if (jobType != RESTORE && jobType != WIPE_PROFILE)
                continue;
            if (strcmp(this->titles[i].productCode, "OHBC") == 0)
                continue;
            if (titles[i].is_Inject && source_user != -1)
                continue;
            this->titles[i].currentDataSource.candidateToBeProcessed = true;
            this->titles[i].currentDataSource.selectedToBeProcessed = true;
        }
        // to recover title from "candidate title" index
        this->c2t.push_back(i);
        this->titles[i].currentDataSource.lastErrCode = 0;
    }
    candidatesCount = (int) this->c2t.size();
}

/**
 * @brief Construct a new Batch Job Title Select State  for BatchBackup
 * 
 * @param titles 
 * @param titlesCount 
 * @param titleType 
 * @param excludes 
 * @param jobType 
 */
BatchJobTitleSelectState::BatchJobTitleSelectState(Title *titles, int titlesCount, eTitleType titleType, std::unique_ptr<ExcludesCfg> &excludes, eJobType jobType) : titles(titles),
                                                                                                                                                                     titlesCount(titlesCount),
                                                                                                                                                                     titleType(titleType),
                                                                                                                                                                     excludes(excludes),
                                                                                                                                                                     jobType(jobType),
                                                                                                                                                                     working_backupset_list(jobType == CEMU_DOLPHIN_EXPORT ? BackupSetList::currentExportSetList : BackupSetList::currentBackupSetList) {

    c2t.clear();
    // from the subset of titles with backup data, filter out the ones without the specified user info
    for (int i = 0; i < this->titlesCount; i++) {
        this->titles[i].currentDataSource.batchBackupState = NOT_TRIED;

        //uint32_t highID = this->titles[i].highID;
        //uint32_t lowID = this->titles[i].lowID;
        bool isWii = titles[i].is_Wii || titles[i].noFwImg;

        //skipped cases
        if ((strcmp(this->titles[i].shortName, "DONT TOUCH ME") == 0) ||
            (this->titles[i].badMetadata) ||
            (jobType == CEMU_DOLPHIN_EXPORT ? !this->titles[i].saveInit : !hasSavedataToBackup(&this->titles[i])) ||
            (isWii && (strcmp(this->titles[i].productCode, "OHBC") == 0)) ||
            (this->titles[i].is_Inject && this->titles[i].vWiiHighID == 0) ||
            (this->titles[i].highID == 0) || (this->titles[i].lowID == 0) ||
            (this->titles[i].is_Inject && jobType == CEMU_DOLPHIN_EXPORT)) {
            this->titles[i].currentDataSource.selectedForBackup = false;
            this->titles[i].currentDataSource.candidateForBackup = false;
            excludedFromCandidates++;
            continue;
        }

        // candidates to backup
        this->titles[i].currentDataSource.selectedForBackup = true;
        this->titles[i].currentDataSource.candidateForBackup = true;

        // to recover title from "candidate title" index
        this->c2t.push_back(i);
        this->titles[i].currentDataSource.lastErrCode = 0;
    }
    candidatesCount = (int) this->c2t.size();

    if (GlobalCfg::global->getAlwaysApplyExcludes())
        if (excludes->read())
            excludes->applyConfig();

    batch2job();
};

void BatchJobTitleSelectState::updateC2t() {
    int j = 0;
    for (int i = 0; i < this->titlesCount; i++) {
        if (!this->titles[i].currentDataSource.candidateToBeProcessed)
            continue;
        c2t[j++] = i;
    }
}

// BatchJobTitleSelect uses candidateToBeProcessed for UI management, but BatchBackup needs candidateForBackup for processing.
// And all batch tasks can call a batch backup, so we need both set of variables simultaneously.
// Quick fix - These functions move these variables back & forth so we can unify batchBackup with JobTitleSelect
void BatchJobTitleSelectState::batch2job() {
    for (int i = 0; i < this->titlesCount; i++) {
        this->titles[i].currentDataSource.candidateToBeProcessed = this->titles[i].currentDataSource.candidateForBackup;
        this->titles[i].currentDataSource.selectedToBeProcessed = this->titles[i].currentDataSource.selectedForBackup;
        this->titles[i].currentDataSource.batchJobState = this->titles[i].currentDataSource.batchBackupState;
    }
}

void BatchJobTitleSelectState::job2batch() {
    for (int i = 0; i < this->titlesCount; i++) {
        this->titles[i].currentDataSource.candidateForBackup = this->titles[i].currentDataSource.candidateToBeProcessed;
        this->titles[i].currentDataSource.selectedForBackup = this->titles[i].currentDataSource.selectedToBeProcessed;
        this->titles[i].currentDataSource.batchBackupState = this->titles[i].currentDataSource.batchJobState;
    }
}

void BatchJobTitleSelectState::render() {
    if (this->state == STATE_DO_SUBSTATE) {
        if (this->subState == nullptr) {
            OSFatal("SubState was null");
        }
        this->subState->render();
        return;
    }
    if (this->state == STATE_BATCH_JOB_TITLE_SELECT) {
        int nameVWiiOffset = 0;
        if (titleType == VWII)
            nameVWiiOffset = 1;

        const char *menuTitle, *screenOptions, *nextActionBrief, *lastActionBriefOk;
        switch (jobType) {
            case RESTORE:
                menuTitle = _("Batch Restore - Select");
                screenOptions = _("\\ue003\\ue07e: Set/Unset  \\ue045\\ue046: Set/Unset All  \\ue000: Restore titles  \\ue001: Back");
                nextActionBrief = _(">> Restore");
                lastActionBriefOk = _("|Restored|");
                break;
            case PROFILE_TO_PROFILE:
                menuTitle = _("Batch ProfileCopy - Select");
                screenOptions = _("\\ue003\\ue07e: Set/Unset  \\ue045\\ue046: Set/Unset All  \\ue000: ProfileCopy  \\ue001: Back");
                nextActionBrief = _(">> Copy");
                lastActionBriefOk = _("|Copied|");
                break;
            case MOVE_PROFILE:
                menuTitle = _("Batch ProfileMove - Select");
                screenOptions = _("\\ue003\\ue07e: Set/Unset  \\ue045\\ue046: Set/Unset All  \\ue000: ProfileMove  \\ue001: Back");
                nextActionBrief = _(">> Move");
                lastActionBriefOk = _("|Moved|");
                break;
            case WIPE_PROFILE:
                menuTitle = _("Batch Wipe - Select");
                screenOptions = _("\\ue003\\ue07e: Set/Unset  \\ue045\\ue046: Set/Unset All  \\ue000: WipeProfile  \\ue001: Back");
                nextActionBrief = _(">> Wipe");
                lastActionBriefOk = _("|Wiped|");
                break;
            case COPY_FROM_NAND_TO_USB:
                menuTitle = _("Batch Copy To USB - Select");
                screenOptions = _("\\ue003\\ue07e: Set/Unset  \\ue045\\ue046: Set/Unset All  \\ue000: CopyToUSB  \\ue001: Back");
                nextActionBrief = _(">> Copy");
                lastActionBriefOk = _("|Copied|");
                break;
            case COPY_FROM_USB_TO_NAND:
                menuTitle = _("Batch Copy To NAND - Select");
                screenOptions = _("\\ue003\\ue07e: Set/Unset  \\ue045\\ue046: Set/Unset All  \\ue000: CopyToNAND  \\ue001: Back");
                nextActionBrief = _(">> Copy");
                lastActionBriefOk = _("|Copied|");
                break;
            case BACKUP:
                menuTitle = _("Batch Backup - Select & Go");
                screenOptions = _("\\ue003\\ue07eSet/Unset  \\ue045\\ue046Set/Unset All  \\ue002Excludes  \\ue000Backup  \\ue001Back");
                nextActionBrief = _(">> Backup");
                lastActionBriefOk = _("|Saved|");
                break;
            case CEMU_DOLPHIN_EXPORT:
                menuTitle = _("Emul Export - Select & Go");
                screenOptions = _("\\ue003\\ue07eSet/Unset  \\ue045\\ue046Set/Unset All  \\ue002Excludes  \\ue000Export  \\ue001Back");
                nextActionBrief = _(">> Export");
                lastActionBriefOk = _("|Exported|");
                break;
            default:
                menuTitle = "";
                screenOptions = "";
                nextActionBrief = "";
                lastActionBriefOk = "";
                break;
        }
        DrawUtils::setFontColor(COLOR_INFO);
        Console::consolePrintPosAligned(0, 4, 1, menuTitle);

        DrawUtils::setFontColor(COLOR_TEXT);
        Console::consolePrintPosAligned(0, 4, 2, _("%s Sort: %s \\ue084"),
                                        (this->titleSort > 0) ? (this->sortAscending ? "\ue083 \u2193" : "\ue083 \u2191") : "", this->sortNames[this->titleSort]);
        if ((this->titles == nullptr) || (this->titlesCount == 0 || (this->candidatesCount == 0))) {
            DrawUtils::endDraw();
            Console::showMessage(ERROR_SHOW, _("There are no titles matching selected filters."));
            this->noTitles = true;
            DrawUtils::beginDraw();
            DrawUtils::setRedraw(true);
            return;
        }
        Console::consolePrintPosAligned(39, 4, 2, _("%s Sort: %s \\ue084"),
                                        (this->titleSort > 0) ? (this->sortAscending ? "\ue083 \u2193" : "\ue083 \u2191") : "", this->sortNames[this->titleSort]);
        std::string nxtAction;
        std::string lastState;
        for (int i = 0; i < MAX_TITLE_SHOW; i++) {
            if (i + this->scroll < 0 || i + this->scroll >= (int) this->candidatesCount)
                break;
            //bool isWii = this->titles[c2t[i + this->scroll]].is_Wii;

            if (this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed) {
                DrawUtils::setFontColorByCursor(COLOR_LIST, COLOR_LIST_SELECTED_SELECT_ICON, cursorPos, i);
                Console::consolePrintPos(M_OFF, i + 2, "\ue071");
            }

            if (this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed && this->titles[c2t[i + this->scroll]].is_Inject) {
                DrawUtils::setFontColorByCursor(COLOR_LIST_INJECT, COLOR_LIST_INJECT_AT_CURSOR, cursorPos, i);
                Console::consolePrintPos(M_OFF, i + 2, "\ue071");
            }

            if (this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed)
                DrawUtils::setFontColorByCursor(COLOR_LIST, COLOR_LIST_AT_CURSOR, cursorPos, i);
            else
                DrawUtils::setFontColorByCursor(COLOR_LIST_SKIPPED, COLOR_LIST_SKIPPED_AT_CURSOR, cursorPos, i);

            if (this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed && this->titles[c2t[i + this->scroll]].is_Inject) {
                DrawUtils::setFontColorByCursor(COLOR_LIST_INJECT, COLOR_LIST_INJECT_AT_CURSOR, cursorPos, i);
            }
            if (strcmp(this->titles[c2t[i + this->scroll]].shortName, "DONT TOUCH ME") == 0) {
                DrawUtils::setFontColorByCursor(COLOR_LIST_DANGER, COLOR_LIST_DANGER_AT_CURSOR, cursorPos, i);
                if (!this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed)
                    Console::consolePrintPos(M_OFF, i + 2, "\ue010");
            }
            if (this->titles[c2t[i + this->scroll]].currentDataSource.batchJobState == KO) {
                DrawUtils::setFontColorByCursor(COLOR_LIST_DANGER, COLOR_LIST_DANGER_AT_CURSOR, cursorPos, i);
                if (!this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed)
                    Console::consolePrintPos(M_OFF, i + 2, "\ue00a");
            }
            if (this->titles[c2t[i + this->scroll]].currentDataSource.batchJobState == ABORTED) {
                DrawUtils::setFontColorByCursor(COLOR_LIST_DANGER, COLOR_LIST_DANGER_AT_CURSOR, cursorPos, i);
                if (!this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed)
                    Console::consolePrintPos(M_OFF, i + 2, "\ue00b");
            }
            if (this->titles[c2t[i + this->scroll]].currentDataSource.batchJobState == OK) {
                DrawUtils::setFontColorByCursor(COLOR_LIST_RESTORE_SUCCESS, COLOR_LIST_RESTORE_SUCCESS_AT_CURSOR, cursorPos, i);
                Console::consolePrintPos(M_OFF, i + 2, "\ue008");
            }

            switch (this->titles[c2t[i + this->scroll]].currentDataSource.batchJobState) {
                case NOT_TRIED:
                    lastState = "";
                    nxtAction = this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed ? nextActionBrief : _(">> Skip");
                    break;
                case OK:
                    lastState = _("[OK]");
                    nxtAction = lastActionBriefOk;
                    break;
                case ABORTED:
                    if (this->titles[c2t[i + this->scroll]].currentDataSource.batchBackupState == KO)
                        lastState = _("[AB-BackupFailed]");
                    else
                        lastState = _("[AB]");
                    nxtAction = this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed ? _(">> Retry") : _(">> Skip");
                    break;
                case WR:
                    lastState = _("[WR]");
                    nxtAction = this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed ? _(">> Retry") : _(">> Skip");
                    break;
                case KO:
                    lastState = _("[KO]");
                    nxtAction = this->titles[c2t[i + this->scroll]].currentDataSource.selectedToBeProcessed ? _(">> Retry") : _(">> Skip");
                    break;
                default:
                    lastState = "";
                    nxtAction = "";
                    break;
            }

// make the name shorter so status after batch operation can be seen. utf8 safe.
#define SHORTNAME_LENGTH 256
#define MAX_CHARS        32
            char shortName[SHORTNAME_LENGTH];
            const char *full_short_name = this->titles[c2t[i + this->scroll]].shortName;
            uint8_t number_of_chars = 0;
            unsigned bytes = 0;
            for (bytes = 0; bytes < strnlen(full_short_name, SHORTNAME_LENGTH - 1) && number_of_chars < MAX_CHARS;) {
                size_t cplen;
                if ((full_short_name[bytes] & 0xf8) == 0xf0)
                    cplen = 4;
                else if ((full_short_name[bytes] & 0xf0) == 0xe0)
                    cplen = 3;
                else if ((full_short_name[bytes] & 0xe0) == 0xc0)
                    cplen = 2;
                else
                    cplen = 1;
                bytes += cplen;
                number_of_chars++;
            }

            for (unsigned i = 0; i < bytes; i++)
                shortName[i] = full_short_name[i];
            shortName[bytes] = '\0';

            Console::consolePrintPos(M_OFF + 3 + nameVWiiOffset, i + 2, "    %s %s%s%s%s %s%s",
                                     shortName,
                                     this->titles[c2t[i + this->scroll]].isTitleOnUSB ? "(USB)" : "(NAND)",
                                     this->titles[c2t[i + this->scroll]].isTitleDupe ? " [D]" : "",
                                     (this->titles[c2t[i + this->scroll]].noFwImg && !this->titles[c2t[i + this->scroll]].is_Wii) ? " [vWiiInject]" : "",
                                     this->titles[c2t[i + this->scroll]].saveInit ? "" : " [No Init]",
                                     lastState.c_str(),
                                     nxtAction.c_str());
            if (this->titles[c2t[i + this->scroll]].iconBuf != nullptr) {
                if (titleType == VWII)
                    DrawUtils::drawRGB5A3((M_OFF + 2 + X_OFFSET) * 12, (i + 3) * 24 + 8, 0.25,
                                          titles[c2t[i + this->scroll]].iconBuf);
                else
                    DrawUtils::drawTGA((M_OFF + 3 + X_OFFSET) * 12 - 5, (i + 3) * 24 + 4, 0.18, this->titles[c2t[i + this->scroll]].iconBuf);
            }
        }
        DrawUtils::setFontColor(COLOR_TEXT);
        Console::consolePrintPos(-1, 2 + cursorPos, "\u2192");
        Console::consolePrintPosAligned(17, 4, 2, screenOptions);
    }
}

ApplicationState::eSubState BatchJobTitleSelectState::update(Input *input) {
    if (this->state == STATE_BATCH_JOB_TITLE_SELECT) {
        if (input->get(ButtonState::TRIGGER, Button::B) || noTitles)
            return SUBSTATE_RETURN;
        if (input->get(ButtonState::TRIGGER, Button::R)) {
            this->titleSort = (this->titleSort + 1) % 4;
            TitleUtils::sortTitle(this->titles, this->titles + this->titlesCount, this->titleSort, this->sortAscending);
            this->updateC2t();
            return SUBSTATE_RUNNING;
        }
        if (input->get(ButtonState::TRIGGER, Button::L)) {
            if (this->titleSort > 0) {
                this->sortAscending = !this->sortAscending;
                TitleUtils::sortTitle(this->titles, this->titles + this->titlesCount, this->titleSort, this->sortAscending);
                this->updateC2t();
            }
            return SUBSTATE_RUNNING;
        }
        if (input->get(ButtonState::TRIGGER, Button::A)) {
            for (int i = 0; i < titlesCount; i++) {
                if (this->titles[i].currentDataSource.selectedToBeProcessed)
                    goto processSelectedTitles;
            }
            Console::showMessage(ERROR_SHOW, _("Please select some titles to work on"));
            return SUBSTATE_RUNNING;
        processSelectedTitles:
            if (jobType == BACKUP || jobType == CEMU_DOLPHIN_EXPORT) {
                job2batch();
                executeBatchBackup(jobType == BACKUP ? SAVEMII : EMULATOR);
                batch2job();
            } else
                executeBatchProcess();
            return SUBSTATE_RUNNING;
        }
        if (input->get(ButtonState::TRIGGER, Button::DOWN) || input->get(ButtonState::REPEAT, Button::DOWN)) {
            moveDown();
            return SUBSTATE_RUNNING;
        }
        if (input->get(ButtonState::TRIGGER, Button::UP) || input->get(ButtonState::REPEAT, Button::UP)) {
            moveUp();
            return SUBSTATE_RUNNING;
        }
        if (input->get(ButtonState::TRIGGER, Button::ZR) || input->get(ButtonState::REPEAT, Button::ZR)) {
            moveDown(MAX_TITLE_SHOW / 2 - 1, false);
            return SUBSTATE_RUNNING;
        } else if (input->get(ButtonState::TRIGGER, Button::ZL) || input->get(ButtonState::REPEAT, Button::ZL)) {
            moveUp(MAX_TITLE_SHOW / 2 - 1, false);
            return SUBSTATE_RUNNING;
        }
        if (input->get(ButtonState::TRIGGER, Button::Y) || input->get(ButtonState::TRIGGER, Button::RIGHT) || input->get(ButtonState::TRIGGER, Button::LEFT)) {
            if (this->titles[c2t[cursorPos + this->scroll]].currentDataSource.batchJobState != OK)
                this->titles[c2t[cursorPos + this->scroll]].currentDataSource.selectedToBeProcessed = this->titles[c2t[cursorPos + this->scroll]].currentDataSource.selectedToBeProcessed ? false : true;
            return SUBSTATE_RUNNING;
        }
        if (input->get(ButtonState::TRIGGER, Button::PLUS)) {
            for (int i = 0; i < this->titlesCount; i++) {
                if (!this->titles[i].currentDataSource.candidateToBeProcessed || !this->titles[i].saveInit || this->titles[i].currentDataSource.batchJobState == OK)
                    continue;
                this->titles[i].currentDataSource.selectedToBeProcessed = true;
            }
            return SUBSTATE_RUNNING;
        }
        if (input->get(ButtonState::TRIGGER, Button::MINUS)) {
            for (int i = 0; i < this->titlesCount; i++) {
                if (!this->titles[i].currentDataSource.candidateToBeProcessed)
                    continue;
                this->titles[i].currentDataSource.selectedToBeProcessed = false;
            }
            return SUBSTATE_RUNNING;
        }
        if (input->get(ButtonState::TRIGGER, Button::X) && (jobType == BACKUP || jobType == CEMU_DOLPHIN_EXPORT)) {
            job2batch();
            std::string choices = _("\\ue000  Apply saved excludes\n\\ue045  Save current excludes\n\\ue001  Back");
            bool done = false;
            while (!done) {
                Button choice = Console::promptMultipleChoice(ST_MULTIPLE_CHOICE, choices);
                switch (choice) {
                    case Button::A:
                        if (excludes->read())
                            excludes->applyConfig();
                        done = true;
                        break;
                    case Button::PLUS:
                        if (excludes->getConfig()) {
                            if (savemng::firstSDWrite)
                                sdWriteDisclaimer();
                            if (excludes->save())
                                Console::showMessage(OK_CONFIRM, _("Configuration saved"));
                            else
                                Console::showMessage(ERROR_CONFIRM, _("Error saving configuration"));
                        }
                        done = true;
                        break;
                    case Button::B:
                        done = true;
                        break;
                    default:
                        break;
                }
            }
            batch2job();
            return SUBSTATE_RUNNING;
        }
    } else if (this->state == STATE_DO_SUBSTATE) {
        auto retSubState = this->subState->update(input);
        if (retSubState == SUBSTATE_RUNNING) {
            // keep running.
            return SUBSTATE_RUNNING;
        } else if (retSubState == SUBSTATE_RETURN) {
            this->subState.reset();
            this->state = STATE_BATCH_JOB_TITLE_SELECT;
        }
    }
    return SUBSTATE_RUNNING;
}

void BatchJobTitleSelectState::moveDown(unsigned amount, bool wrap) {
    while (amount--) {
        if (candidatesCount <= MAX_TITLE_SHOW) {
            if (wrap)
                cursorPos = (cursorPos + 1) % candidatesCount;
            else
                cursorPos = std::min(cursorPos + 1, candidatesCount - 1);
        } else if (cursorPos < MAX_WINDOW_SCROLL)
            cursorPos++;
        else if (((cursorPos + scroll + 1) % candidatesCount) != 0)
            scroll++;
        else if (wrap)
            cursorPos = scroll = 0;
    }
}

void BatchJobTitleSelectState::moveUp(unsigned amount, bool wrap) {
    while (amount--) {
        if (scroll > 0)
            cursorPos -= (cursorPos > MAX_WINDOW_SCROLL) ? 1 : 0 * (scroll--);
        else if (cursorPos > 0)
            cursorPos--;
        else {
            // cursorPos == 0
            if (!wrap)
                return;
            if (candidatesCount > MAX_TITLE_SHOW)
                scroll = candidatesCount - (cursorPos = MAX_WINDOW_SCROLL) - 1;
            else
                cursorPos = candidatesCount - 1;
        }
    }
}

void BatchJobTitleSelectState::executeBatchProcess() {

    const char *menuTitle, *taskDescription, *backupDescription, *allUsersInfo, *noUsersInfo, *taskHasFailed, *taskAbortedByUser;

    switch (jobType) {
        case RESTORE:
            menuTitle = _("Batch Restore - Review & Go");
            taskDescription = (titleType == VWII) ? _("- Restore") : _("- Restore from %s to < %s (%s) >");
            backupDescription = (titleType == VWII) ? _("pre-BatchRestore Backup (vWii: %d%s") : _("pre-BatchRestore Backup (WiiU: %d%s");
            allUsersInfo = (titleType == VWII) ? _("- Restore") : _("- Restore allusers");
            noUsersInfo = (titleType == VWII) ? _("- Restore") : _("- Restore no user");
            taskHasFailed = _("%s\n\nRestore failed.\nErrors so far: %d\nDo you want to continue with next title?");
            taskAbortedByUser = _("Batch Restore paused - Do you want to abort?");
            break;
        case PROFILE_TO_PROFILE:
            menuTitle = _("Batch ProfileCopy - Review & Go");
            taskDescription = (titleType == VWII) ? "" : _("- Copy from < %s (%s)> to < %s (%s) >");
            backupDescription = (titleType == VWII) ? "" : _("pre-BatchProfileCopy Backup (WiiU: %d%s");
            allUsersInfo = "";
            noUsersInfo = "";
            taskHasFailed = _("%s\n\nCopy Profile failed.\nErrors so far: %d\nDo you want to continue with next title?");
            taskAbortedByUser = _("Batch ProfileCopy paused - Do you want to abort?");
            break;
        case MOVE_PROFILE:
            menuTitle = _("Batch ProfileMove - Review & Go");
            taskDescription = (titleType == VWII) ? "" : _("- Move < %s (%s)> to < %s (%s) >");
            backupDescription = (titleType == VWII) ? "" : _("pre-BatchProfileMove Backup (WiiU: %d%s");
            allUsersInfo = "";
            noUsersInfo = "";
            taskHasFailed = _("%s\n\nMove Profile failed.\nErrors so far: %d\nDo you want to continue with next title?");
            taskAbortedByUser = _("Batch ProfileMove paused - Do you want to abort?");
            break;
        case WIPE_PROFILE:
            menuTitle = _("Batch Wipe - Review & Go");
            taskDescription = (titleType == VWII) ? _("- Wipe") : _("- Wipe  < %s (%s)>");
            backupDescription = (titleType == VWII) ? _("pre-BatchWipe Backup (vWii: %d%s") : _("pre-BatchWipe Backup (WiiU: %d%s");
            allUsersInfo = (titleType == VWII) ? _("- Wipe") : _("- Wipe allusers");
            noUsersInfo = (titleType == VWII) ? _("- Wipe") : _("- Wipe no user");
            taskHasFailed = _("%s\n\nWipe failed.\nErrors so far: %d\nDo you want to continue with next title?");
            taskAbortedByUser = _("Batch Wipe paused - Do you want to abort?");
            break;
        case COPY_FROM_NAND_TO_USB:
            menuTitle = _("Batch Copy To USB - Review & Go");
            taskDescription = (titleType == VWII) ? "" : _("- Copy from < %s (%s)> to < %s (%s) >");
            backupDescription = (titleType == VWII) ? "" : _("pre-BatchCopyToUSB Backup (WiiU: %d%s");
            allUsersInfo = (titleType == VWII) ? "" : _("- Copy allusers");
            noUsersInfo = (titleType == VWII) ? "" : _("- Copy no user");
            taskHasFailed = _("%s\n\nCopy from NAND to USB failed.\nErrors so far: %d\nDo you want to continue with next title?");
            taskAbortedByUser = _("Batch Copy To USB paused - Do you want to abort?");
            break;
        case COPY_FROM_USB_TO_NAND:
            menuTitle = _("Batch Copy To NAND - Review & Go");
            taskDescription = (titleType == VWII) ? "" : _("- Copy from < %s (%s)> to < %s (%s) >");
            backupDescription = (titleType == VWII) ? "" : _("pre-BatchCopyToNAND Backup (WiiU: %d%s");
            allUsersInfo = (titleType == VWII) ? "" : _("- Copy allusers");
            noUsersInfo = (titleType == VWII) ? "" : _("- Copy no user");
            taskHasFailed = _("%s\n\nCopy from USB to NAND failed.\nErrors so far: %d\nDo you want to continue with next title?");
            taskAbortedByUser = _("Batch Copy To NAND paused - Do you want to abort?");
            break;
        default:
            menuTitle = "";
            taskDescription = "";
            backupDescription = "";
            allUsersInfo = "";
            noUsersInfo = "";
            taskHasFailed = "";
            taskAbortedByUser = "";
            break;
    }
    const char *summaryTemplate;
    std::string summary;
    std::string selectedUserInfo;

    if (titleType == WIIU || titleType == WIIU_SYS) {
        summaryTemplate = _("%s\n\nYou have selected the following options:\n\n%s\n\n%s\n%s\n%s\n\nContinue?\n\n\n");
        if (source_user > -1) {
            switch (jobType) {
                case RESTORE:
                    selectedUserInfo = StringUtils::stringFormat(taskDescription, AccountUtils::getVolAcc()[source_user].persistentID, AccountUtils::getWiiUAcc()[wiiu_user].miiName, AccountUtils::getWiiUAcc()[wiiu_user].persistentID);
                    break;
                case PROFILE_TO_PROFILE:
                case MOVE_PROFILE:
                case COPY_FROM_NAND_TO_USB:
                case COPY_FROM_USB_TO_NAND:
                    selectedUserInfo = StringUtils::stringFormat(taskDescription, AccountUtils::getVolAcc()[source_user].miiName, AccountUtils::getVolAcc()[source_user].persistentID, AccountUtils::getWiiUAcc()[wiiu_user].miiName, AccountUtils::getWiiUAcc()[wiiu_user].persistentID);
                    break;
                case WIPE_PROFILE:
                    selectedUserInfo = StringUtils::stringFormat(taskDescription, AccountUtils::getVolAcc()[source_user].miiName, AccountUtils::getVolAcc()[source_user].persistentID);
                    break;
                default:;
            }
        }
        summary = StringUtils::stringFormat(summaryTemplate,
                                            menuTitle,
                                            (source_user > -1) ? selectedUserInfo.c_str() : (source_user == -1 ? allUsersInfo : noUsersInfo),
                                            (common || source_user == -1) ? _("- Include common savedata: Yes") : _("- Include common savedata: No"),
                                            (wipeBeforeRestore || jobType == WIPE_PROFILE) ? _("- Wipe data: Yes") : _("- Wipe data: No"),
                                            fullBackup ? _("- Perform full backup: Yes") : _("- Perform full backup: No"));
    } else {
        summaryTemplate = _("%s\n\nYou have selected the following options:\n\n%s\n\n%s\n%s\n\nContinue?\n\n");
        summary = StringUtils::stringFormat(summaryTemplate, menuTitle, taskDescription,
                                            (wipeBeforeRestore || jobType == WIPE_PROFILE) ? _("- Wipe data: Yes") : _("- Wipe data: No"),
                                            fullBackup ? _("- Perform full backup: Yes") : _("- Perform full backup: No"));
    }

    if (!Console::promptConfirm(ST_WARNING, summary))
        return;

    bool injectedFound = false;
    bool noInitFound = false;
    for (int i = 0; i < titlesCount; i++) {
        if (!this->titles[i].currentDataSource.selectedToBeProcessed)
            continue;
        if (!injectedFound && this->titles[i].is_Inject && jobType == RESTORE) {
            if (!Console::promptConfirm(ST_WARNING, _("You have selected some injected titles.\nIf its restore fails, try them again as a vWii title.\n\nYou can continue.")))
                return;
            injectedFound = true;
        }
        if (!noInitFound && !this->titles[i].saveInit && jobType == RESTORE) {
            if (!Console::promptConfirm(ST_WARNING, _("You have selected uninitialized titles.\nIf its restore fails, run the Game to create \nsome initial savedata and try again.\n\nYou can continue.")))
                return;
            noInitFound = true;
        }
        if (injectedFound && noInitFound)
            break;
    }

    InProgress::totalSteps = InProgress::currentStep = 0;
    InProgress::abortTask = false;
    int jobErrorsCounter = 0;
    for (int i = 0; i < titlesCount; i++) {
        if (!this->titles[i].currentDataSource.selectedToBeProcessed)
            continue;
        InProgress::totalSteps++;
    }

    if (fullBackup) {
        const std::string batchDatetime = getNowDateForFolder();
        for (int i = 0; i < titlesCount; i++)
            this->titles[i].currentDataSource.selectedForBackup = false;
        for (int i = 0; i < titlesCount; i++) {
            if (!this->titles[i].currentDataSource.selectedToBeProcessed)
                continue;
            Title &targetTitle = (jobType == COPY_FROM_NAND_TO_USB || jobType == COPY_FROM_USB_TO_NAND) ? this->titles[this->titles[i].dupeID] : this->titles[i];
            targetTitle.currentDataSource.selectedForBackup = true;
        }
        InProgress::totalSteps = InProgress::totalSteps + countTitlesToSave(this->titles, this->titlesCount, ONLY_SELECTED_TITLES);
        int titles_ok_counter = 0;
        int titles_failed_counter = backupAllSave(this->titles, this->titlesCount, batchDatetime, titles_ok_counter, ONLY_SELECTED_TITLES);
        if (InProgress::abortTask) { // user has aborted job in the backup phase, we can safely remove the backupset
            InProgress::totalSteps = InProgress::currentStep = 1;
            InProgress::titleName.assign(batchDatetime);
            if (!wipeBackupSet(batchDatetime, true))
                writeBackupAllMetadata(batchDatetime, _("ERROR WIPING BACKUPSET"),BACKUPSET_WIPE_ERROR);
            BackupSetList::currentBackupSetList->setIsInitializationRequired(true);
            return;
        }
        BackupSetList::currentBackupSetList->setIsInitializationRequired(true);
        std::string tag = StringUtils::stringFormat(backupDescription, titles_ok_counter, titles_failed_counter == 0 ? ")" : "+E)");
        writeBackupAllMetadata(batchDatetime, tag.c_str(), titles_failed_counter == 0 ? BACKUPSET_OK : BACKUPSET_CONTAIN_ERRORS);
    }

    for (int i = 0; i < titlesCount; i++) {
        Title &sourceTitle = this->titles[i];
        Title &targetTitle = (jobType == COPY_FROM_NAND_TO_USB || jobType == COPY_FROM_USB_TO_NAND) ? this->titles[this->titles[i].dupeID] : this->titles[i];

        if (!sourceTitle.currentDataSource.selectedToBeProcessed)
            continue;
        InProgress::currentStep++;
        int retCode = 0;

        if (fullBackup)
            if (!(targetTitle.currentDataSource.batchBackupState == OK || targetTitle.currentDataSource.batchBackupState == OK_NO_DATA)) {
                sourceTitle.currentDataSource.batchJobState = ABORTED; // job task will only be executed if the title backup has been OK
                continue;
            }

        if (jobType == RESTORE && source_user == -1 && GlobalCfg::global->getDontAllowUndefinedProfiles()) {
            if (!checkIfProfilesInTitleBackupExist(&sourceTitle, 0)) {
                sourceTitle.currentDataSource.batchJobState = ABORTED;
                Console::showMessage(ERROR_CONFIRM, _("%s\n\nTask aborted: would have restored savedata to a non-existent profile.\n\nTry to restore using 'from/to user' options"), titles[i].shortName);
                continue;
            }
        }
        if ((jobType == COPY_FROM_NAND_TO_USB || jobType == COPY_FROM_USB_TO_NAND) && source_user == -1 && GlobalCfg::global->getDontAllowUndefinedProfiles()) {
            std::string path = (sourceTitle.isTitleOnUSB ? (FSUtils::getUSB() + "/usr/save").c_str() : "storage_mlc01:/usr/save");
            std::string srcPath = StringUtils::stringFormat("%s/%08x/%08x/%s", path.c_str(), sourceTitle.highID, sourceTitle.lowID, "user");
            if (!checkIfAllProfilesInFolderExists(srcPath)) {
                sourceTitle.currentDataSource.batchJobState = ABORTED;
                Console::showMessage(ERROR_CONFIRM, _("%s\n\nTask aborted: would have restored savedata to a non-existent profile.\n\nTry to restore using 'from/to user' options"), titles[i].shortName);
                continue;
            }
        }

        if (jobType == RESTORE && sourceTitle.currentDataSource.backupFormat == DATA_BIN) {
            if (!canRestoreDataBin(&sourceTitle, 0, SAVEMII_SLOT, NON_INTERACTIVE)) {
                sourceTitle.currentDataSource.batchJobState = KO;
                sourceTitle.currentDataSource.lastErrCode = 1024;
                jobErrorsCounter++;
                continue;
            }
        }

        std::string getDynamicBackupBasePath_str = getDynamicBackupBasePath(&targetTitle);
        const char *game_backup_base_path = getDynamicBackupBasePath_str.c_str();
        bool targetHasCommonSave = hasCommonSave(&targetTitle, false, false, 0, 0, false, game_backup_base_path);
        bool effectiveCommon = common && sourceTitle.currentDataSource.hasCommonSavedata;

        std::string noSpace{};
        if (jobType == RESTORE)
            noSpace = SaveSpace::checkRestore(&sourceTitle, 0, source_user, wiiu_user, effectiveCommon, sourceTitle.currentDataSource.backupFormat, SAVEMII_SLOT, wipeBeforeRestore);
        else if (jobType == PROFILE_TO_PROFILE)
            noSpace = SaveSpace::checkCopy(&sourceTitle, &targetTitle, source_user, wiiu_user, SKIP_COMMON, USE_SD_OR_STORAGE_PROFILES, wipeBeforeRestore);
        else if (jobType == COPY_FROM_NAND_TO_USB || jobType == COPY_FROM_USB_TO_NAND)
            noSpace = SaveSpace::checkCopy(&sourceTitle, &targetTitle, source_user, wiiu_user, effectiveCommon, USE_SD_OR_STORAGE_PROFILES, wipeBeforeRestore);
        if (!noSpace.empty()) {
            sourceTitle.currentDataSource.batchJobState = KO;
            sourceTitle.currentDataSource.lastErrCode = SaveSpace::NO_SPACE;
            jobErrorsCounter++;
            const std::string failedTitle = sourceTitle.shortName + ("\n\n" + noSpace);
            if (!Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), StringUtils::stringFormat(taskHasFailed, failedTitle.c_str(), jobErrorsCounter)))
                break;
            continue;
        }

        if (wipeBeforeRestore || jobType == WIPE_PROFILE) {
            switch (source_user) {
                case -2:
                    if (effectiveCommon && targetHasCommonSave)
                        retCode = wipeSavedata(&targetTitle, -2, INCLUDE_COMMON, NON_INTERACTIVE);
                    break;
                case -1:
                    if (hasSavedata(&targetTitle, false, 0, game_backup_base_path))
                        retCode = wipeSavedata(&targetTitle, -1, INCLUDE_COMMON, NON_INTERACTIVE);
                    break;
                default: //source_user > -1
                    if (effectiveCommon && targetHasCommonSave)
                        retCode = wipeSavedata(&targetTitle, -2, INCLUDE_COMMON, NON_INTERACTIVE);
                    const char *targetProfile = (jobType == WIPE_PROFILE) ? AccountUtils::getVolAcc()[this->source_user].persistentID : AccountUtils::getWiiUAcc()[this->wiiu_user].persistentID;
                    bool targeHasProfileSavedata = hasProfileSave(&targetTitle, false, false, targetProfile, 0, 0, false, game_backup_base_path);
                    if (sourceTitle.currentDataSource.hasProfileSavedata && targeHasProfileSavedata) {
                        switch (jobType) {
                            case RESTORE:
                            case PROFILE_TO_PROFILE:
                            case COPY_FROM_NAND_TO_USB:
                            case COPY_FROM_USB_TO_NAND:
                                retCode += wipeSavedata(&targetTitle, wiiu_user, SKIP_COMMON, NON_INTERACTIVE);
                                break;
                            case WIPE_PROFILE: // in this case we allow to delete users not created in the console, so we use source_user.
                                retCode += wipeSavedata(&sourceTitle, source_user, SKIP_COMMON, NON_INTERACTIVE, USE_SD_OR_STORAGE_PROFILES);
                                break;
                            case MOVE_PROFILE: // moveSavedataToOtherProfile wipes the target user by itself
                            default:;
                        }
                    }
                    break;
            }
        }
        if (wipeBeforeRestore && retCode != 0 && jobType != WIPE_PROFILE) {
            this->titles[i].currentDataSource.batchJobState = ABORTED;
            continue;
        }

        int globalRetCode = retCode << 8;
        switch (jobType) {
            case RESTORE:
                retCode = restoreSavedata(&this->titles[i], 0, source_user, wiiu_user, effectiveCommon, this->titles[i].currentDataSource.backupFormat, SAVEMII_SLOT, NON_INTERACTIVE); //always from slot 0
                break;
            case PROFILE_TO_PROFILE:
                retCode = copySavedataToOtherProfile(&this->titles[i], source_user, wiiu_user, NON_INTERACTIVE, USE_SD_OR_STORAGE_PROFILES);
                break;
            case MOVE_PROFILE:
                retCode = moveSavedataToOtherProfile(&this->titles[i], source_user, wiiu_user, NON_INTERACTIVE, USE_SD_OR_STORAGE_PROFILES);
                break;
            case COPY_FROM_NAND_TO_USB:
            case COPY_FROM_USB_TO_NAND:
                retCode = copySavedataToOtherDevice(&sourceTitle, &targetTitle, source_user, wiiu_user, effectiveCommon, NON_INTERACTIVE, USE_SD_OR_STORAGE_PROFILES);
                break;
            default:
                break;
        }

        if (retCode == 0) {
            sourceTitle.currentDataSource.batchJobState = OK;
        } else if (retCode > 0) {
            this->titles[i].currentDataSource.batchJobState = KO;
            jobErrorsCounter++;
            std::string errorMessage = StringUtils::stringFormat(taskHasFailed, titles[i].shortName, jobErrorsCounter);
            this->titles[i].currentDataSource.lastErrCode = (globalRetCode + retCode);
            if (!Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), errorMessage.c_str()))
                break;
        } else if (retCode < 0)
            this->titles[i].currentDataSource.batchJobState = ABORTED;

        if (this->titles[i].currentDataSource.batchJobState == OK) // || this->titles[i].currentDataSource.batchJobState == WR)
            this->titles[i].currentDataSource.selectedToBeProcessed = false;

        globalRetCode = globalRetCode + retCode;
        this->titles[i].currentDataSource.lastErrCode = globalRetCode;

        if (InProgress::abortTask) {
            if (Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), taskAbortedByUser))
                break;
            else
                InProgress::abortTask = false;
        }
    }

    //showSummary:
    int titlesOK = 0;
    int titlesAborted = 0;
    int titlesWarning = 0;
    int titlesKO = 0;
    int titlesSkipped = 0;
    int titlesNotInitialized = 0;
    std::vector<std::string> failedTitles;
    for (int i = 0; i < this->candidatesCount; i++) {
        if (this->titles[c2t[i]].highID == 0 || this->titles[c2t[i]].lowID == 0 || (this->titles[c2t[i]].is_Inject && this->titles[c2t[i]].vWiiHighID == 0)) // we will count them as "not initialized" TODO: Verify if this titles have already been skipped
            titlesNotInitialized++;
        std::string failedTitle;
        switch (this->titles[c2t[i]].currentDataSource.batchJobState) {
            case OK:
                titlesOK++;
                break;
            case WR:
                titlesWarning++;
                break;
            case KO:
                titlesKO++;
                failedTitle.assign(this->titles[c2t[i]].shortName);
                failedTitles.push_back(failedTitle);
                break;
            case ABORTED:
                titlesAborted++;
                break;
            default:
                titlesSkipped++;
                break;
        }
    }

    showBatchStatusCounters(titlesOK, titlesAborted, titlesWarning, titlesKO, titlesSkipped, titlesNotInitialized, failedTitles);
}

/**
 * @brief backup of selected titles. accepts backup_layout. if backup_layout == EMULATOR, it does not write backupset metadada nor call backupset lazy initializaton
 * 
 */
void BatchJobTitleSelectState::executeBatchBackup(eBackupLayout backup_layout /*= SAVEMII*/) {

    InProgress::totalSteps = countTitlesToSave(this->titles, this->titlesCount, true);
    InProgress::currentStep = 0;
    InProgress::abortTask = false;
    const std::string batchDatetime = getNowDateForFolder();
    std::string backupSet_path_prefix = BackupSetList::get_backupSet_path_prefix(backup_layout);
    int titles_ok_counter = 0;
    int titles_failed_counter = backupAllSave(this->titles, this->titlesCount, batchDatetime, titles_ok_counter, ONLY_SELECTED_TITLES, backup_layout);
    if (InProgress::abortTask) {
        if (Console::promptConfirm((Style) (ST_YES_NO | ST_ERROR), _("Do you want to wipe this incomplete batch backup?"))) {
            InProgress::totalSteps = InProgress::currentStep = 1;
            InProgress::titleName.assign(batchDatetime);
            if (!wipeBackupSet(batchDatetime, true, backup_layout)) {
                writeBackupAllMetadata(backupSet_path_prefix, batchDatetime, _("ERROR WIPING BACKUPSET"),BACKUPSET_WIPE_ERROR);
                working_backupset_list->setIsInitializationRequired(true);
            }
            for (int i = 0; i < this->candidatesCount; i++) {                            // we have deleted the backup, so we must reset title state
                if (this->titles[c2t[i]].currentDataSource.selectedToBeProcessed) {      // backup all save has (partially) unset selectedForBackup,
                    this->titles[c2t[i]].currentDataSource.batchBackupState = NOT_TRIED; // but we can use selectedTobeProcessed to reset only
                    this->titles[c2t[i]].currentDataSource.selectedForBackup = true;     // titles belonging to the las task execution
                }
            }
            return;
        }
    }

    working_backupset_list->setIsInitializationRequired(true);

    int titlesOK = 0;
    int titlesAborted = 0;
    int titlesWarning = 0;
    int titlesKO = 0;
    int titlesSkipped = 0;
    int titlesNotInitialized = 0;
    std::vector<std::string> failedTitles;
    for (int i = 0; i < this->candidatesCount; i++) {
        uint32_t highID = this->titles[c2t[i]].noFwImg ? this->titles[c2t[i]].vWiiHighID : this->titles[c2t[i]].highID;
        uint32_t lowID = this->titles[c2t[i]].noFwImg ? this->titles[c2t[i]].vWiiLowID : this->titles[c2t[i]].lowID;
        if (highID == 0 || lowID == 0) { //|| !this->titles[c2t[i]].saveInit)  - notInit have been marked with backup OK
            titlesNotInitialized++;
            continue;
        }
        std::string failedTitle;
        switch (this->titles[c2t[i]].currentDataSource.batchBackupState) {
            case OK:
                titlesOK++;
                break;
            case WR:
                titlesWarning++;
                break;
            case KO:
                titlesKO++;
                failedTitle.assign(this->titles[c2t[i]].shortName);
                failedTitles.push_back(failedTitle);
                break;
            case ABORTED:
                titlesAborted++;
                break;
            default:
                titlesSkipped++;
                break;
        }
    }

    std::string tag;
    if (titles_ok_counter > 0 && titles_failed_counter == 0) {
        tag = StringUtils::stringFormat(InProgress::abortTask ? _("STOPPED - %d %s title%s OK") : _("PARTIAL - %d %s title%s OK"),
                                        titles_ok_counter,
                                        (titleType == VWII ? "vWii" : (titleType == WIIU ? "Wii U" : "WiiU Sys")),
                                        (titles_ok_counter == 1) ? "" : "s");
    } else if (titles_ok_counter == 0) {
        tag = StringUtils::stringFormat(_("FAILED - No titles"));
    } else if (titles_failed_counter > 0) {
        tag = StringUtils::stringFormat(_("FAILED - OK/KO > %s: %d/%d"),
                                        (titleType == VWII ? "vWii" : (titleType == WIIU ? "Wii U" : "WiiU Sys")),
                                        titles_ok_counter,
                                        titles_failed_counter);
    }

    if (backup_layout == EMULATOR)
        tag = (titleType == VWII ? "Dolphin - " : "CEMU - ") + tag;

    writeBackupAllMetadata(backupSet_path_prefix, batchDatetime, tag.c_str(), titles_failed_counter == 0 && !InProgress::abortTask ? BACKUPSET_OK : BACKUPSET_CONTAIN_ERRORS);


    showBatchStatusCounters(titlesOK, titlesAborted, titlesWarning, titlesKO, titlesSkipped, titlesNotInitialized, failedTitles);
}