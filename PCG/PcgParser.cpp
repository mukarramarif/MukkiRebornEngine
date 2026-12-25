#include "PCG/PcgParser.h"

#include "PCG/PcgLexer.h"

#include <string>
#include <vector>

namespace mukki
{
namespace
{

std::string FormatTokenError(const PcgToken& token, const std::string& message)
{
    return std::to_string(token.line) + ":" + std::to_string(token.column) + ": " + message;
}

// Units accepted after a number literal. Their meaning is validated semantically.
bool IsUnitIdentifier(std::string_view text)
{
    return text == "deg" || text == "degrees" || text == "m" || text == "m2" || text == "km" ||
           text == "x" || text == "%" || text == "s";
}

class PcgParser
{
public:
    explicit PcgParser(std::vector<PcgToken> tokens)
        : m_tokens(std::move(tokens))
    {
    }

    bool Parse(PcgAst& ast, std::string& error)
    {
        ast = PcgAst{};
        while (Peek().type != PcgTokenType::End)
        {
            if (AcceptIdentifier("catalog"))
            {
                const PcgToken& valueToken = Peek();
                if (valueToken.type != PcgTokenType::String)
                {
                    error = FormatTokenError(valueToken, "expected a string after 'catalog'");
                    return false;
                }
                ast.catalog = valueToken.text;
                Advance();
                continue;
            }

            if (AcceptIdentifier("rule"))
            {
                PcgRule rule{};
                if (!ParseRule(rule, error))
                {
                    return false;
                }
                ast.rules.push_back(std::move(rule));
                continue;
            }

            error = FormatTokenError(Peek(), "expected 'catalog' or 'rule'");
            return false;
        }
        return true;
    }

private:
    const PcgToken& Peek() const { return m_tokens[m_position]; }

    void Advance()
    {
        if (m_position + 1u < m_tokens.size())
        {
            ++m_position;
        }
    }

    bool IsIdentifier(std::string_view text) const
    {
        return Peek().type == PcgTokenType::Identifier && Peek().text == text;
    }

    bool AcceptIdentifier(std::string_view text)
    {
        if (!IsIdentifier(text))
        {
            return false;
        }
        Advance();
        return true;
    }

    bool IsSymbol(std::string_view text) const
    {
        return Peek().type == PcgTokenType::Symbol && Peek().text == text;
    }

    bool AcceptSymbol(std::string_view text)
    {
        if (!IsSymbol(text))
        {
            return false;
        }
        Advance();
        return true;
    }

    bool ExpectIdentifier(std::string_view text, const char* what, std::string& error)
    {
        if (!AcceptIdentifier(text))
        {
            error = FormatTokenError(Peek(), std::string{"expected "} + what);
            return false;
        }
        return true;
    }

    bool ExpectSymbol(std::string_view text, const char* what, std::string& error)
    {
        if (!AcceptSymbol(text))
        {
            error = FormatTokenError(Peek(), std::string{"expected "} + what);
            return false;
        }
        return true;
    }

    bool ParseRule(PcgRule& rule, std::string& error)
    {
        const PcgToken& nameToken = Peek();
        if (nameToken.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(nameToken, "expected a rule name after 'rule'");
            return false;
        }
        rule.name = nameToken.text;
        rule.line = nameToken.line;
        Advance();

        if (!ExpectSymbol(":", "':' after the rule name", error))
        {
            return false;
        }

        const PcgToken& hostToken = Peek();
        if (hostToken.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(hostToken, "expected the host node type after ':'");
            return false;
        }
        rule.match.hostType = hostToken.text;
        rule.match.line = hostToken.line;
        Advance();

        if (!ExpectSymbol("{", "'{' after the host type", error))
        {
            return false;
        }

        bool hasMatch = false;
        bool hasReplace = false;
        while (Peek().type != PcgTokenType::Symbol || Peek().text != "}")
        {
            if (Peek().type == PcgTokenType::End)
            {
                error = FormatTokenError(Peek(), "unexpected end of file inside a rule");
                return false;
            }
            if (AcceptIdentifier("match"))
            {
                if (!ParseMatch(rule.match, error))
                {
                    return false;
                }
                hasMatch = true;
            }
            else if (AcceptIdentifier("replace"))
            {
                if (!ParseReplace(rule, error))
                {
                    return false;
                }
                hasReplace = true;
            }
            else if (AcceptIdentifier("embed"))
            {
                if (!ParseEmbedBlock(rule, error))
                {
                    return false;
                }
            }
            else
            {
                error = FormatTokenError(Peek(), "expected 'match', 'replace' or 'embed'");
                return false;
            }
        }
        Advance(); // '}'

        if (!hasMatch)
        {
            error = FormatTokenError(
                {PcgTokenType::Identifier, rule.name, 0.0f, rule.line, 1},
                "rule '" + rule.name + "' has no match block");
            return false;
        }
        if (!hasReplace)
        {
            error = FormatTokenError(
                {PcgTokenType::Identifier, rule.name, 0.0f, rule.line, 1},
                "rule '" + rule.name + "' has no replace block");
            return false;
        }
        return true;
    }

    bool ParseMatch(PcgMatch& match, std::string& error)
    {
        if (!ExpectSymbol("{", "'{' after 'match'", error))
        {
            return false;
        }

        const PcgToken& hostNameToken = Peek();
        if (hostNameToken.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(hostNameToken, "expected the host declaration in the match block");
            return false;
        }
        match.hostName = hostNameToken.text;
        match.line = hostNameToken.line;
        Advance();

        if (!ExpectSymbol(":", "':' after the host name", error))
        {
            return false;
        }

        const PcgToken& hostTypeToken = Peek();
        if (hostTypeToken.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(hostTypeToken, "expected the host node type");
            return false;
        }
        match.hostType = hostTypeToken.text;
        Advance();

        while (AcceptIdentifier("guard"))
        {
            PcgGuard guard{};
            if (!ParseGuard(guard, error))
            {
                return false;
            }
            match.guards.push_back(std::move(guard));
        }

        return ExpectSymbol("}", "'}' after the match block", error);
    }

    bool ParseGuard(PcgGuard& guard, std::string& error)
    {
        guard.line = Peek().line;

        if (!ParseField(guard.field, error))
        {
            return false;
        }

        const PcgToken& opToken = Peek();
        if (opToken.type == PcgTokenType::Identifier && opToken.text == "in")
        {
            guard.op = "in";
            Advance();
        }
        else if (opToken.type == PcgTokenType::Symbol &&
                 (opToken.text == "==" || opToken.text == "!=" || opToken.text == "<" ||
                  opToken.text == "<=" || opToken.text == ">" || opToken.text == ">="))
        {
            guard.op = opToken.text;
            Advance();
        }
        else
        {
            error = FormatTokenError(opToken, "expected a comparison operator or 'in'");
            return false;
        }

        return ParseValue(guard.value, error);
    }

    // Parses "ident ('.' ident)*" and joins the parts with '.'. A leading "host."
    // qualifier is dropped so the AST field names match the validator's field tables
    // ("biome", "patchA.biome", ...).
    bool ParseField(std::string& field, std::string& error)
    {
        const PcgToken& first = Peek();
        if (first.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(first, "expected a field name");
            return false;
        }

        if (first.text == "host" && m_position + 1u < m_tokens.size() &&
            m_tokens[m_position + 1u].type == PcgTokenType::Symbol &&
            m_tokens[m_position + 1u].text == ".")
        {
            Advance(); // 'host'
            Advance(); // '.'
            const PcgToken& part = Peek();
            if (part.type != PcgTokenType::Identifier)
            {
                error = FormatTokenError(part, "expected a field name after 'host.'");
                return false;
            }
            field = part.text;
            Advance();
        }
        else
        {
            field = first.text;
            Advance();
        }

        while (AcceptSymbol("."))
        {
            const PcgToken& part = Peek();
            if (part.type != PcgTokenType::Identifier)
            {
                error = FormatTokenError(part, "expected a field name after '.'");
                return false;
            }
            field += ".";
            field += part.text;
            Advance();
        }
        return true;
    }

    bool ParseReplace(PcgRule& rule, std::string& error)
    {
        if (!ExpectSymbol("{", "'{' after 'replace'", error))
        {
            return false;
        }

        while (Peek().type != PcgTokenType::Symbol || Peek().text != "}")
        {
            if (Peek().type == PcgTokenType::End)
            {
                error = FormatTokenError(Peek(), "unexpected end of file inside a replace block");
                return false;
            }
            if (AcceptIdentifier("edge"))
            {
                PcgEdge edge{};
                if (!ParseEdge(edge, error))
                {
                    return false;
                }
                rule.edges.push_back(std::move(edge));
                continue;
            }

            PcgNodeSpec node{};
            if (!ParseNode(node, error))
            {
                return false;
            }
            rule.nodes.push_back(std::move(node));
        }
        Advance(); // '}'
        return true;
    }

    bool ParseNode(PcgNodeSpec& node, std::string& error)
    {
        node.line = Peek().line;

        const PcgToken& nameToken = Peek();
        if (nameToken.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(nameToken, "expected a node name in the replace block");
            return false;
        }
        node.name = nameToken.text;
        Advance();

        if (!ExpectSymbol(":", "':' after the node name", error))
        {
            return false;
        }

        const PcgToken& typeToken = Peek();
        if (typeToken.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(typeToken, "expected the node type after ':'");
            return false;
        }
        node.type = typeToken.text;
        Advance();

        if (!AcceptSymbol("("))
        {
            return true;
        }

        const char* positionalName = node.type == "asset" ? "id" : "host";
        if (!ParseArguments(node.args, positionalName, error))
        {
            return false;
        }
        return ExpectSymbol(")", "')' after the node arguments", error);
    }

    bool ParseArguments(
        std::vector<PcgArgument>& args,
        const char* positionalName,
        std::string& error)
    {
        while (Peek().type != PcgTokenType::Symbol || Peek().text != ")")
        {
            if (Peek().type == PcgTokenType::End)
            {
                error = FormatTokenError(Peek(), "unexpected end of file inside an argument list");
                return false;
            }

            // "along host" positional form.
            if (IsIdentifier("along"))
            {
                PcgArgument argument{};
                argument.name = "along";
                Advance();
                const PcgToken& hostToken = Peek();
                if (hostToken.type != PcgTokenType::Identifier)
                {
                    error = FormatTokenError(hostToken, "expected a node name after 'along'");
                    return false;
                }
                PcgValue value{};
                value.kind = PcgValue::Kind::Ident;
                value.text = hostToken.text;
                argument.value = std::move(value);
                args.push_back(std::move(argument));
                Advance();
            }
            else if (Peek().type == PcgTokenType::Identifier && m_position + 1u < m_tokens.size() &&
                     m_tokens[m_position + 1u].type == PcgTokenType::Symbol &&
                     m_tokens[m_position + 1u].text == "=")
            {
                // Named argument.
                PcgArgument argument{};
                if (!ParseArgument(argument, error))
                {
                    return false;
                }
                args.push_back(std::move(argument));
            }
            else if (Peek().type == PcgTokenType::Identifier)
            {
                // Bare positional argument (scatter host / asset id).
                PcgArgument argument{};
                argument.name = positionalName;
                PcgValue value{};
                value.kind = PcgValue::Kind::Ident;
                value.text = Peek().text;
                argument.value = std::move(value);
                args.push_back(std::move(argument));
                Advance();
            }
            else
            {
                error = FormatTokenError(Peek(), "expected a node argument");
                return false;
            }

            if (AcceptSymbol(","))
            {
                continue;
            }
            if (Peek().type == PcgTokenType::Symbol && Peek().text == ")")
            {
                break;
            }
            error = FormatTokenError(Peek(), "expected ',' or ')' after the argument");
            return false;
        }
        return true;
    }

    bool ParseArgument(PcgArgument& argument, std::string& error)
    {
        argument.name = Peek().text;
        Advance();
        if (!ExpectSymbol("=", "'=' after the argument name", error))
        {
            return false;
        }
        return ParseValue(argument.value, error);
    }

    bool ParseValue(PcgValue& value, std::string& error)
    {
        const PcgToken& token = Peek();

        if (token.type == PcgTokenType::String)
        {
            value.kind = PcgValue::Kind::String;
            value.text = token.text;
            Advance();
            return true;
        }

        if (token.type == PcgTokenType::Identifier)
        {
            if (token.text == "true" || token.text == "false")
            {
                value.kind = PcgValue::Kind::Bool;
                value.text = token.text;
                Advance();
                return true;
            }
            value.kind = PcgValue::Kind::Ident;
            value.text = token.text;
            Advance();
            return true;
        }

        if (token.type == PcgTokenType::Symbol && token.text == "{")
        {
            Advance();
            std::vector<std::pair<std::string, float>> weights{};
            std::vector<std::string> values{};
            bool weighted = false;
            while (Peek().type != PcgTokenType::Symbol || Peek().text != "}")
            {
                const PcgToken& entryToken = Peek();
                if (entryToken.type != PcgTokenType::Identifier)
                {
                    error = FormatTokenError(entryToken, "expected an identifier in the list");
                    return false;
                }
                std::string entry = entryToken.text;
                Advance();

                if (AcceptSymbol(":"))
                {
                    weighted = true;
                    const PcgToken& weightToken = Peek();
                    if (weightToken.type != PcgTokenType::Number)
                    {
                        error = FormatTokenError(weightToken, "expected a weight number after ':'");
                        return false;
                    }
                    weights.push_back({std::move(entry), weightToken.number});
                    Advance();
                }
                else
                {
                    values.push_back(std::move(entry));
                }

                if (AcceptSymbol(","))
                {
                    continue;
                }
                if (Peek().type == PcgTokenType::Symbol && Peek().text == "}")
                {
                    break;
                }
                error = FormatTokenError(Peek(), "expected ',' or '}' in the list");
                return false;
            }
            Advance(); // '}'

            value.kind = weighted ? PcgValue::Kind::WeightedList : PcgValue::Kind::EnumSet;
            value.weights = std::move(weights);
            value.values = std::move(values);
            return true;
        }

        if (token.type == PcgTokenType::Number)
        {
            value.kind = PcgValue::Kind::Number;
            value.number = token.number;
            Advance();

            // Optional unit: "26 deg" or "0.05 / m2".
            if (AcceptSymbol("/"))
            {
                const PcgToken& unitToken = Peek();
                if (unitToken.type != PcgTokenType::Identifier || !IsUnitIdentifier(unitToken.text))
                {
                    error = FormatTokenError(unitToken, "expected a unit after '/'");
                    return false;
                }
                value.unit = unitToken.text;
                Advance();
            }
            else if (Peek().type == PcgTokenType::Identifier && IsUnitIdentifier(Peek().text))
            {
                value.unit = Peek().text;
                Advance();
            }

            // Range: "0.6 .. 1.4".
            if (IsSymbol(".."))
            {
                Advance();
                const PcgToken& maxToken = Peek();
                if (maxToken.type != PcgTokenType::Number)
                {
                    error = FormatTokenError(maxToken, "expected a number after '..'");
                    return false;
                }
                value.kind = PcgValue::Kind::Range;
                value.number2 = maxToken.number;
                Advance();
                if (Peek().type == PcgTokenType::Identifier && IsUnitIdentifier(Peek().text))
                {
                    value.unit = Peek().text;
                    Advance();
                }
            }
            return true;
        }

        error = FormatTokenError(token, "expected a value");
        return false;
    }

    bool ParseEdge(PcgEdge& edge, std::string& error)
    {
        edge.line = Peek().line;

        const PcgToken& from = Peek();
        if (from.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(from, "expected the source node of the edge");
            return false;
        }
        edge.from = from.text;
        Advance();

        if (!ExpectSymbol("-", "'-' after the source node", error))
        {
            return false;
        }

        const PcgToken& typeToken = Peek();
        if (typeToken.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(typeToken, "expected the edge type after '-'");
            return false;
        }
        edge.type = typeToken.text;
        Advance();

        if (!ExpectSymbol("->", "'->' after the edge type", error))
        {
            return false;
        }

        const PcgToken& to = Peek();
        if (to.type != PcgTokenType::Identifier)
        {
            error = FormatTokenError(to, "expected the target node of the edge");
            return false;
        }
        edge.to = to.text;
        Advance();
        return true;
    }

    bool ParseEmbedBlock(PcgRule& rule, std::string& error)
    {
        if (!ExpectSymbol("{", "'{' after 'embed'", error))
        {
            return false;
        }

        while (Peek().type != PcgTokenType::Symbol || Peek().text != "}")
        {
            PcgEmbed embed{};
            embed.line = Peek().line;

            const PcgToken& hostToken = Peek();
            if (hostToken.type != PcgTokenType::Identifier || hostToken.text != "host")
            {
                error = FormatTokenError(hostToken, "expected 'host' in the embed block");
                return false;
            }
            Advance();

            if (!ExpectSymbol(".", "'.' after 'host'", error))
            {
                return false;
            }

            const PcgToken& fieldToken = Peek();
            if (fieldToken.type != PcgTokenType::Identifier)
            {
                error = FormatTokenError(fieldToken, "expected the host edge field after '.'");
                return false;
            }
            embed.sourceField = fieldToken.text;
            Advance();

            if (!ExpectSymbol("->", "'->' after the field", error))
            {
                return false;
            }

            const PcgToken& targetToken = Peek();
            if (targetToken.type != PcgTokenType::Identifier)
            {
                error = FormatTokenError(targetToken, "expected the embed target node");
                return false;
            }
            embed.target = targetToken.text;
            Advance();

            rule.embeds.push_back(std::move(embed));
        }
        Advance(); // '}'
        return true;
    }

    std::vector<PcgToken> m_tokens{};
    std::size_t m_position = 0;
};

} // namespace

bool ParsePcgProgram(std::string_view source, PcgAst& ast, std::string& error)
{
    error.clear();
    ast = PcgAst{};

    std::vector<PcgToken> tokens{};
    if (!LexPcgProgram(source, tokens, error))
    {
        return false;
    }

    PcgParser parser{std::move(tokens)};
    return parser.Parse(ast, error);
}

} // namespace mukki
