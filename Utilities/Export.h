#pragma once

// Shared-library export macros. mukki_core, mukki_engine and game modules are built as shared
// libraries; Windows requires explicit dllexport/dllimport on the C ABI and helpers used across the
// module boundary. Linux builds use default visibility and only need the annotation on the game
// module entry point.

#if defined(_WIN32)
#if defined(MRE_CORE_EXPORTS)
#define MRE_CORE_API __declspec(dllexport)
#elif defined(MRE_CORE_IMPORTS)
#define MRE_CORE_API __declspec(dllimport)
#else
#define MRE_CORE_API
#endif

#if defined(MRE_ENGINE_EXPORTS)
#define MRE_ENGINE_API __declspec(dllexport)
#elif defined(MRE_ENGINE_IMPORTS)
#define MRE_ENGINE_API __declspec(dllimport)
#else
#define MRE_ENGINE_API
#endif

#if defined(MRE_GAME_EXPORTS)
#define MRE_GAME_API __declspec(dllexport)
#elif defined(MRE_GAME_IMPORTS)
#define MRE_GAME_API __declspec(dllimport)
#else
#define MRE_GAME_API
#endif
#else
#if defined(MRE_CORE_EXPORTS) || defined(MRE_CORE_IMPORTS)
#define MRE_CORE_API __attribute__((visibility("default")))
#else
#define MRE_CORE_API
#endif

#if defined(MRE_ENGINE_EXPORTS) || defined(MRE_ENGINE_IMPORTS)
#define MRE_ENGINE_API __attribute__((visibility("default")))
#else
#define MRE_ENGINE_API
#endif

#if defined(MRE_GAME_EXPORTS) || defined(MRE_GAME_IMPORTS)
#define MRE_GAME_API __attribute__((visibility("default")))
#else
#define MRE_GAME_API
#endif
#endif

// Explicitly marks the single C entry point exported by a loadable game module.
#define MRE_GAME_MODULE_ENTRY extern "C" MRE_GAME_API
