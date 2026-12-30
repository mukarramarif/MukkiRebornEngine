#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace mukki
{

// Platform-neutral wrapper around LoadLibrary/GetProcAddress (Windows) and dlopen/dlsym (Linux).
// Game modules are resolved at runtime; no executable links a game module target at build time.
class DynamicLibrary
{
public:
    DynamicLibrary() = default;
    ~DynamicLibrary();

    DynamicLibrary(const DynamicLibrary&) = delete;
    DynamicLibrary& operator=(const DynamicLibrary&) = delete;
    DynamicLibrary(DynamicLibrary&&) noexcept;
    DynamicLibrary& operator=(DynamicLibrary&&) noexcept;

    [[nodiscard]] bool Load(const std::filesystem::path& path, std::string& error);
    void Unload();
    [[nodiscard]] bool IsLoaded() const noexcept { return m_handle != nullptr; }

    [[nodiscard]] void* GetSymbol(std::string_view name, std::string& error) const;

    // Applies the platform prefix/suffix to a module base name unless it already carries a library
    // extension (e.g. "mukki_game_flight" -> "mukki_game_flight.dll" / "libmukki_game_flight.so").
    [[nodiscard]] static std::string FormatModuleName(std::string_view name);

private:
    void* m_handle = nullptr;
};

} // namespace mukki
