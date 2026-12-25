#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mukki
{

enum class PcgTokenType : std::uint8_t
{
    Identifier, // also covers keywords; the parser interprets the text
    Number,
    String,
    Symbol,
    End,
};

struct PcgToken
{
    PcgTokenType type = PcgTokenType::End;
    std::string text{}; // identifier / string contents / symbol text
    float number = 0.0f;
    std::int32_t line = 1;
    std::int32_t column = 1;
};

// Tokenizes a .pcgg program. Comments start with '#' and run to the end of the line. On failure
// returns false and `error` contains a "line:column: message" description.
[[nodiscard]] bool LexPcgProgram(
    std::string_view source,
    std::vector<PcgToken>& tokens,
    std::string& error);

} // namespace mukki
