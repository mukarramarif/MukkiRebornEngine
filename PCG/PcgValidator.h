#pragma once

#include <string>

#include "PCG/PcgAst.h"
#include "PCG/PcgCatalog.h"

namespace mukki
{

// Statically validates a parsed program against the asset catalog: node/edge/field names, guard
// operators and units, asset and variant references, source links and embed targets. Returns
// false with a "rule 'X' (line N): message" description on the first error.
[[nodiscard]] bool ValidatePcgProgram(
    const PcgAst& ast,
    const PcgCatalog& catalog,
    std::string& error);

} // namespace mukki
