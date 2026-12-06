#pragma once

#include <cstddef>
#include <cstdint>

// The parts of ZHMTools' ResourceLib that the scene export uses. The SDKs' development packages have no ResourceLib
// headers or import library, so the functions are looked up in the game's ResourceLib DLL that the SDK installs next to
// the game: ResourceLib_HM3.dll for HITMAN 3, ResourceLib_KNT.dll for 007 First Light.

struct JsonString {
    const char* JsonData;
    size_t StrSize;
};

struct StringView {
    const char* Data;
    size_t Size;
};

// Converts a game structure to JSON. Returns nullptr if ResourceLib cannot convert it, or if it is not loaded.
JsonString* RL_GameStructToJson(const char* p_StructureType, const void* p_Structure, size_t p_Size);

void RL_FreeJsonString(JsonString* p_JsonString);

// Finds the name of a property from its CRC32 ID. Returns an empty view if it is unknown, or if ResourceLib is not
// loaded.
StringView RL_GetPropertyName(uint32_t p_PropertyId);
