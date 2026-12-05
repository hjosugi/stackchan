#pragma once
#include "sdkconfig.h"

// Force-include for C and C++: the board's sdkconfig otherwise overrides -D.
// K151 has PSRAM; only the NimBLE host's buffers move there, not radio DMA.
#undef CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_INTERNAL
#undef CONFIG_NIMBLE_MEM_ALLOC_MODE_INTERNAL
#define CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL 1
#define CONFIG_NIMBLE_MEM_ALLOC_MODE_EXTERNAL 1
#undef CONFIG_BT_NIMBLE_MAX_CONNECTIONS
#define CONFIG_BT_NIMBLE_MAX_CONNECTIONS 1
