#include "ResourceLib.h"

#include <Logging.h>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

namespace {
    using GameStructToJsonFn = JsonString* (*)(const char*, const void*, size_t);
    using FreeJsonStringFn = void (*)(JsonString*);
    using GetPropertyNameFn = StringView (*)(uint32_t);

    struct ResourceLibFunctions {
        GameStructToJsonFn GameStructToJson = nullptr;
        FreeJsonStringFn FreeJsonString = nullptr;
        GetPropertyNameFn GetPropertyName = nullptr;
    };

    const ResourceLibFunctions& Functions() {
        static const ResourceLibFunctions s_Functions = [] {
            ResourceLibFunctions s_Result;
            HMODULE s_Module = GetModuleHandleW(L"ResourceLib_HM3.dll");

            if (!s_Module) {
                s_Module = LoadLibraryW(L"ResourceLib_HM3.dll");
            }

            if (!s_Module) {
                Logger::Error(
                    "[NavKitSDKMod] Could not load ResourceLib_HM3.dll. Property names and values will be missing "
                    "from the scene. Is ZHMModSDK installed correctly?"
                );
                return s_Result;
            }

            s_Result.GameStructToJson = reinterpret_cast<GameStructToJsonFn>(
                GetProcAddress(s_Module, "HM3_GameStructToJson")
            );
            s_Result.FreeJsonString = reinterpret_cast<FreeJsonStringFn>(
                GetProcAddress(s_Module, "HM3_FreeJsonString")
            );
            s_Result.GetPropertyName = reinterpret_cast<GetPropertyNameFn>(
                GetProcAddress(s_Module, "HM3_GetPropertyName")
            );

            if (!s_Result.GameStructToJson || !s_Result.FreeJsonString || !s_Result.GetPropertyName) {
                Logger::Error("[NavKitSDKMod] ResourceLib_HM3.dll is missing functions the scene export uses.");
            }

            return s_Result;
        }();

        return s_Functions;
    }
}

JsonString* HM3_GameStructToJson(const char* p_StructureType, const void* p_Structure, size_t p_Size) {
    const auto s_Function = Functions().GameStructToJson;
    return s_Function ? s_Function(p_StructureType, p_Structure, p_Size) : nullptr;
}

void HM3_FreeJsonString(JsonString* p_JsonString) {
    if (const auto s_Function = Functions().FreeJsonString; s_Function && p_JsonString) {
        s_Function(p_JsonString);
    }
}

StringView HM3_GetPropertyName(uint32_t p_PropertyId) {
    const auto s_Function = Functions().GetPropertyName;
    return s_Function ? s_Function(p_PropertyId) : StringView { nullptr, 0 };
}
