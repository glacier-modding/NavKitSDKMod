#pragma once

#include <cstddef>
#include <cstdint>

// The parts of ZHMTools' ResourceLib that the scene export uses. The SDK's development package has no ResourceLib
// headers or import library, so the functions are looked up in the ResourceLib_HM3.dll that the SDK installs next to
// the game.

struct JsonString {
    const char* JsonData;
    size_t StrSize;
};

struct StringView {
    const char* Data;
    size_t Size;
};

// Converts a game structure to JSON. Returns nullptr if ResourceLib cannot convert it, or if it is not loaded.
JsonString* HM3_GameStructToJson(const char* p_StructureType, const void* p_Structure, size_t p_Size);

void HM3_FreeJsonString(JsonString* p_JsonString);

// Finds the name of a property from its CRC32 ID. Returns an empty view if it is unknown, or if ResourceLib is not
// loaded.
StringView HM3_GetPropertyName(uint32_t p_PropertyId);
