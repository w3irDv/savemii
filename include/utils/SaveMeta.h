#pragma once

#include <cstdint>
#include <savemng.h>
#include <string>
#include <vector>

// What the console keeps of a save besides the savedata: meta.xml, iconTex.tga and saveinfo.xml, or title.tmd in vWii

bool canWipeMetadata(const Title *title);
std::string getWarningOfMetadataWipe(const Title *title);
bool initializeWiiUTitle(Title *title, std::string &errorMessage, int &errorCode);
bool initializeVWiiInjectTitle(Title *title, std::string &errorMessage, int &errorCode);
bool updateSaveinfo(Title *title, int8_t source_user, int8_t wiiu_user, eJobType jobType, uint8_t slot, Title *source_title, std::string &errorMessage, int &errorCode);
void removeFromSaveinfo(const Title *title, const std::vector<std::string> &folders);
