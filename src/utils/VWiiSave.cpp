#include <string>
#include <utils/FSUtils.h>
#include <utils/StringUtils.h>
#include <utils/VWiiSave.h>
#include <vector>

static uint64_t readNumber(const uint8_t *bytes, int size) {
    uint64_t number = 0;
    while (size-- > 0)
        number = number << 8 | *bytes++;
    return number;
}

static std::optional<uint32_t> groupIn(const std::string &tmd) {
    constexpr uint32_t GROUP_ID = 0x198;
    std::vector<uint8_t> group;
    if (FSUtils::loadFilePart(tmd.c_str(), GROUP_ID, 2, group) != 2)
        return std::nullopt;
    return (uint32_t) readNumber(group.data(), 2);
}

/// @brief Each line of uid.sys has a title id and its number. Only the console can add one: savemii must never write this file
static std::optional<uint32_t> numberOf(uint64_t titleID) {
    constexpr size_t LINE = 8 + 4;
    std::vector<uint8_t> lines;
    if (FSUtils::loadFile("storage_slcc01:/sys/uid.sys", lines) <= 0)
        return std::nullopt;
    for (size_t i = 0; i + LINE <= lines.size(); i += LINE)
        if (readNumber(&lines[i], 8) == titleID)
            return (uint32_t) readNumber(&lines[i + 8], 4);
    return std::nullopt;
}

/// @return empty if the title was never started in this console
std::optional<VWiiSave::Owner> VWiiSave::ownerOf(const Title *title) {
    const uint32_t highID = title->noFwImg ? title->vWiiHighID : title->highID;
    const uint32_t lowID = title->noFwImg ? title->vWiiLowID : title->lowID;

    std::optional<uint32_t> group = groupIn(StringUtils::stringFormat("storage_slcc01:/title/%08x/%08x/content/title.tmd", highID, lowID));
    if (!group && title->is_Inject)
        group = groupIn(StringUtils::stringFormat("%s/usr/title/%08x/%08x/code/rvlt.tmd", title->isTitleOnUSB ? FSUtils::getUSB().c_str() : "storage_mlc01:", title->highID, title->lowID));
    const std::optional<uint32_t> number = group ? numberOf((uint64_t) highID << 32 | lowID) : std::nullopt;
    if (!number)
        return std::nullopt;
    return Owner{*number, *group};
}
