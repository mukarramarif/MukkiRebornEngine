#include "Utilities/DynamicLibrary.h"

#include <string>
#include <utility>

#include "Utilities/PathUtils.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace mukki
{

DynamicLibrary::~DynamicLibrary()
{
    Unload();
}

DynamicLibrary::DynamicLibrary(DynamicLibrary&& other) noexcept
    : m_handle(other.m_handle)
{
    other.m_handle = nullptr;
}

DynamicLibrary& DynamicLibrary::operator=(DynamicLibrary&& other) noexcept
{
    if (this != &other)
    {
        Unload();
        m_handle = other.m_handle;
        other.m_handle = nullptr;
    }
    return *this;
}

bool DynamicLibrary::Load(const std::filesystem::path& path, std::string& error)
{
    error.clear();
    Unload();

#ifdef _WIN32
    const std::wstring widePath = path.wstring();
    HMODULE module = LoadLibraryW(widePath.c_str());
    if (module == nullptr)
    {
        const DWORD code = GetLastError();
        error = "failed to load module '" + PathToUtf8(path) + "' (Windows error " + std::to_string(code) + ")";
        return false;
    }
    m_handle = module;
#else
    const std::string utf8Path = PathToUtf8(path);
    void* handle = dlopen(utf8Path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr)
    {
        const char* detail = dlerror();
        error = "failed to load module '" + utf8Path + "': " + (detail != nullptr ? detail : "unknown error");
        return false;
    }
    m_handle = handle;
#endif
    return true;
}

void DynamicLibrary::Unload()
{
    if (m_handle == nullptr)
    {
        return;
    }
#ifdef _WIN32
    FreeLibrary(static_cast<HMODULE>(m_handle));
#else
    dlclose(m_handle);
#endif
    m_handle = nullptr;
}

void* DynamicLibrary::GetSymbol(std::string_view name, std::string& error) const
{
    error.clear();
    if (m_handle == nullptr)
    {
        error = "cannot resolve a symbol from an unloaded library";
        return nullptr;
    }

    const std::string symbolName(name);
#ifdef _WIN32
    FARPROC symbol = GetProcAddress(static_cast<HMODULE>(m_handle), symbolName.c_str());
    if (symbol == nullptr)
    {
        error = "symbol '" + symbolName + "' not found in module (Windows error " +
                std::to_string(GetLastError()) + ")";
        return nullptr;
    }
    return reinterpret_cast<void*>(symbol);
#else
    dlerror();
    void* symbol = dlsym(m_handle, symbolName.c_str());
    if (const char* detail = dlerror(); detail != nullptr)
    {
        error = "symbol '" + symbolName + "' not found: " + detail;
        return nullptr;
    }
    return symbol;
#endif
}

std::string DynamicLibrary::FormatModuleName(std::string_view name)
{
    if (name.empty())
    {
        return {};
    }
    const std::filesystem::path path{std::string(name)};
    if (path.has_extension())
    {
        return std::string(name);
    }
#ifdef _WIN32
    return std::string(name) + ".dll";
#elif defined(__APPLE__)
    return "lib" + std::string(name) + ".dylib";
#else
    return "lib" + std::string(name) + ".so";
#endif
}

} // namespace mukki
