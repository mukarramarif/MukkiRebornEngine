#pragma once

#include <string>
#include <string_view>

#include "PCG/PcgAst.h"

namespace mukki
{

// Parses a .pcgg program into an AST. On failure returns false and `error` contains a
// "line:column: message" description.
[[nodiscard]] bool ParsePcgProgram(std::string_view source, PcgAst& ast, std::string& error);

} // namespace mukki
