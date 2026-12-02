#include "PcgLexer.h"

#include <cctype>
#include <cstdlib>
#include <string>

namespace mukki
{
namespace
{

std::string FormatError(std::int32_t line, std::int32_t column, const std::string& message)
{
    return std::to_string(line) + ":" + std::to_string(column) + ": " + message;
}

bool IsIdentifierStart(char character)
{
    return std::isalpha(static_cast<unsigned char>(character)) || character == '_';
}

bool IsIdentifierPart(char character)
{
    return std::isalnum(static_cast<unsigned char>(character)) || character == '_';
}

} // namespace

bool LexPcgProgram(std::string_view source, std::vector<PcgToken>& tokens, std::string& error)
{
    tokens.clear();
    error.clear();

    std::size_t position = 0;
    std::int32_t line = 1;
    std::int32_t column = 1;

    const auto advance = [&]() {
        if (position < source.size() && source[position] == '\n')
        {
            ++line;
            column = 1;
        }
        else
        {
            ++column;
        }
        ++position;
    };

    const auto emit = [&](PcgTokenType type, std::string text, float number = 0.0f,
                          std::int32_t tokenLine = 0, std::int32_t tokenColumn = 0) {
        PcgToken token{};
        token.type = type;
        token.text = std::move(text);
        token.number = number;
        token.line = tokenLine;
        token.column = tokenColumn;
        tokens.push_back(std::move(token));
    };

    while (position < source.size())
    {
        const char character = source[position];

        // Whitespace.
        if (character == ' ' || character == '\t' || character == '\r' || character == '\n')
        {
            advance();
            continue;
        }

        // Comments.
        if (character == '#')
        {
            while (position < source.size() && source[position] != '\n')
            {
                advance();
            }
            continue;
        }

        const std::int32_t tokenLine = line;
        const std::int32_t tokenColumn = column;

        // Strings.
        if (character == '"')
        {
            advance();
            std::string text{};
            bool closed = false;
            while (position < source.size())
            {
                const char next = source[position];
                if (next == '"')
                {
                    advance();
                    closed = true;
                    break;
                }
                if (next == '\n')
                {
                    error = FormatError(tokenLine, tokenColumn, "unterminated string literal");
                    return false;
                }
                if (next == '\\' && position + 1u < source.size())
                {
                    advance();
                    const char escaped = source[position];
                    switch (escaped)
                    {
                    case 'n':
                        text.push_back('\n');
                        break;
                    case 't':
                        text.push_back('\t');
                        break;
                    case '"':
                        text.push_back('"');
                        break;
                    case '\\':
                        text.push_back('\\');
                        break;
                    default:
                        text.push_back(escaped);
                        break;
                    }
                    advance();
                    continue;
                }
                text.push_back(next);
                advance();
            }
            if (!closed)
            {
                error = FormatError(tokenLine, tokenColumn, "unterminated string literal");
                return false;
            }
            emit(PcgTokenType::String, std::move(text), 0.0f, tokenLine, tokenColumn);
            continue;
        }

        // Numbers.
        if (std::isdigit(static_cast<unsigned char>(character)))
        {
            const std::size_t start = position;
            while (position < source.size() &&
                   (std::isdigit(static_cast<unsigned char>(source[position])) ||
                    source[position] == '.'))
            {
                advance();
            }
            // Optional exponent.
            if (position < source.size() &&
                (source[position] == 'e' || source[position] == 'E'))
            {
                const std::size_t exponentStart = position;
                advance();
                if (position < source.size() &&
                    (source[position] == '+' || source[position] == '-'))
                {
                    advance();
                }
                const std::size_t digitStart = position;
                while (position < source.size() &&
                       std::isdigit(static_cast<unsigned char>(source[position])))
                {
                    advance();
                }
                if (position == digitStart)
                {
                    position = exponentStart; // 'e' is actually part of an identifier
                }
            }

            const std::string text{source.substr(start, position - start)};
            const float number = std::strtof(text.c_str(), nullptr);
            emit(PcgTokenType::Number, text, number, tokenLine, tokenColumn);
            continue;
        }

        // Identifiers / keywords.
        if (IsIdentifierStart(character))
        {
            const std::size_t start = position;
            while (position < source.size() && IsIdentifierPart(source[position]))
            {
                advance();
            }
            emit(
                PcgTokenType::Identifier,
                std::string{source.substr(start, position - start)},
                0.0f,
                tokenLine,
                tokenColumn);
            continue;
        }

        // Symbols (multi character first).
        const auto peekAt = [&](std::size_t offset) -> char {
            return position + offset < source.size() ? source[position + offset] : '\0';
        };
        const auto emitSymbol = [&](const char* symbol) {
            for (std::size_t index = 0; symbol[index] != '\0'; ++index)
            {
                advance();
            }
            emit(PcgTokenType::Symbol, symbol, 0.0f, tokenLine, tokenColumn);
        };

        if (character == '.' && peekAt(1) == '.')
        {
            emitSymbol("..");
            continue;
        }
        if (character == '-' && peekAt(1) == '>')
        {
            emitSymbol("->");
            continue;
        }
        if (character == '<' && peekAt(1) == '=')
        {
            emitSymbol("<=");
            continue;
        }
        if (character == '>' && peekAt(1) == '=')
        {
            emitSymbol(">=");
            continue;
        }
        if (character == '=' && peekAt(1) == '=')
        {
            emitSymbol("==");
            continue;
        }
        if (character == '!' && peekAt(1) == '=')
        {
            emitSymbol("!=");
            continue;
        }

        switch (character)
        {
        case '{':
        case '}':
        case '(':
        case ')':
        case ',':
        case ':':
        case '=':
        case '<':
        case '>':
        case '.':
        case '/':
        case '-':
        case '+':
        case '*':
            emit(PcgTokenType::Symbol, std::string{character}, 0.0f, tokenLine, tokenColumn);
            advance();
            continue;
        default:
            error = FormatError(
                tokenLine,
                tokenColumn,
                std::string{"unexpected character '"} + character + "'");
            return false;
        }
    }

    emit(PcgTokenType::End, "", 0.0f, line, column);
    return true;
}

} // namespace mukki
