#pragma once

// The SDK's Logger, which has the same functions in every game's SDK.
#if defined(NAVKIT_GAME_KNT)
#include <Logging.hpp>
#else
#include <Logging.h>
#endif
