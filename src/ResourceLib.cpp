#include "ResourceLib.h"

#include "GameLogging.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <string>

namespace {
#if defined(NAVKIT_GAME_HM3)
    constexpr const wchar_t* c_ResourceLibName = L"ResourceLib_HM3.dll";
    constexpr const char* c_ResourceLibNameUtf8 = "ResourceLib_HM3.dll";
    constexpr const char* c_FunctionPrefix = "HM3_";
#elif defined(NAVKIT_GAME_KNT)
    constexpr const wchar_t* c_ResourceLibName = L"ResourceLib_KNT.dll";
    constexpr const char* c_ResourceLibNameUtf8 = "ResourceLib_KNT.dll";
    constexpr const char* c_FunctionPrefix = "KNT_";
#else
#error "ResourceLib is only used by HITMAN 3 and 007 First Light."
#endif

    FARPROC FindFunction(HMODULE p_Module, const char* p_Name) {
        return GetProcAddress(p_Module, (std::string(c_FunctionPrefix) + p_Name).c_str());
    }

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
            HMODULE s_Module = GetModuleHandleW(c_ResourceLibName);

            if (!s_Module) {
                s_Module = LoadLibraryW(c_ResourceLibName);
            }

            if (!s_Module) {
                Logger::Error(
                    "[NavKitSDKMod] Could not load {}. Property names and values will be missing from the scene. Is "
                    "the mod SDK installed correctly?",
                    c_ResourceLibNameUtf8
                );
                return s_Result;
            }

            s_Result.GameStructToJson = reinterpret_cast<GameStructToJsonFn>(
                FindFunction(s_Module, "GameStructToJson")
            );
            s_Result.FreeJsonString = reinterpret_cast<FreeJsonStringFn>(
                FindFunction(s_Module, "FreeJsonString")
            );
            s_Result.GetPropertyName = reinterpret_cast<GetPropertyNameFn>(
                FindFunction(s_Module, "GetPropertyName")
            );

            if (!s_Result.GameStructToJson || !s_Result.FreeJsonString || !s_Result.GetPropertyName) {
                Logger::Error("[NavKitSDKMod] {} is missing functions the scene export uses.", c_ResourceLibNameUtf8);
            }

            return s_Result;
        }();

        return s_Functions;
    }
}

JsonString* RL_GameStructToJson(const char* p_StructureType, const void* p_Structure, size_t p_Size) {
    const auto s_Function = Functions().GameStructToJson;
    return s_Function ? s_Function(p_StructureType, p_Structure, p_Size) : nullptr;
}

void RL_FreeJsonString(JsonString* p_JsonString) {
    if (const auto s_Function = Functions().FreeJsonString; s_Function && p_JsonString) {
        s_Function(p_JsonString);
    }
}

StringView RL_GetPropertyName(uint32_t p_PropertyId) {
    const auto s_Function = Functions().GetPropertyName;
    return s_Function ? s_Function(p_PropertyId) : StringView { nullptr, 0 };
}
