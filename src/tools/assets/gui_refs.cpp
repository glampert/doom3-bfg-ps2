// ================================================================================================
// File: gui_refs.cpp
// Brief: Scan id's .gui window scripts for the strings and includes the world cook follows.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/gui_refs.h"

#include <cctype>

namespace assets
{

bool ScanGuiReferences(std::string_view text, GuiReferences & output, std::string & error)
{
    output = {};
    std::size_t at = 0;
    bool lineStart = true;

    while (at < text.size())
    {
        const char character = text[at];

        if (character == '/' && at + 1 < text.size() && text[at + 1] == '/')
        {
            while (at < text.size() && text[at] != '\n')
            {
                ++at;
            }

            continue;
        }

        if (character == '/' && at + 1 < text.size() && text[at + 1] == '*')
        {
            const std::size_t end = text.find("*/", at + 2);

            if (end == std::string_view::npos)
            {
                error = "an unterminated comment";
                return false;
            }

            at = end + 2;
            continue;
        }

        if (character == '"')
        {
            const std::size_t end = text.find('"', at + 1);

            if (end == std::string_view::npos)
            {
                error = "an unterminated string";
                return false;
            }

            output.strings.emplace_back(text.substr(at + 1, end - at - 1));
            at = end + 1;
            lineStart = false;
            continue;
        }

        // '#include "file"' at the start of a line (after blanks).
        if (character == '#' && lineStart && text.substr(at, 8) == "#include")
        {
            const std::size_t open = text.find('"', at + 8);
            const std::size_t lineEnd = text.find('\n', at);
            const std::size_t close = open == std::string_view::npos ? open : text.find('"', open + 1);

            if (open != std::string_view::npos && close != std::string_view::npos && (lineEnd == std::string_view::npos || close < lineEnd))
            {
                output.includes.emplace_back(text.substr(open + 1, close - open - 1));
                at = close + 1;
                lineStart = false;
                continue;
            }
        }

        lineStart = character == '\n' || (lineStart && (character == ' ' || character == '\t' || character == '\r'));
        ++at;
    }

    return true;
}

bool ReadFontAliases(std::string_view text, std::map<std::string, std::string> & aliases, std::string & error)
{
    static constexpr std::string_view kPrefix = "#font_";
    std::vector<std::string> strings;
    std::size_t at = 0;

    while (at < text.size())
    {
        if (text.compare(at, 2, "//") == 0)
        {
            at = text.find('\n', at);
            at = at == std::string_view::npos ? text.size() : at;
            continue;
        }

        if (text.compare(at, 2, "/*") == 0)
        {
            const std::size_t close = text.find("*/", at + 2);

            if (close == std::string_view::npos)
            {
                error = "unterminated comment";
                return false;
            }

            at = close + 2;
            continue;
        }

        if (text[at] != '"')
        {
            ++at;
            continue;
        }

        // A string ends at the first quote no backslash escapes (the dictionary's text has \" and \\).
        std::string value;
        std::size_t end = at + 1;

        while (end < text.size() && text[end] != '"')
        {
            if (text[end] == '\\' && end + 1 < text.size())
            {
                ++end;
            }

            value.push_back(text[end]);
            ++end;
        }

        if (end >= text.size())
        {
            error = "unterminated string";
            return false;
        }

        strings.push_back(std::move(value));
        at = end + 1;
    }

    for (std::size_t index = 0; index + 1 < strings.size(); index += 2)
    {
        std::string key = strings[index];

        for (char & character : key)
        {
            character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
        }

        if (key.compare(0, kPrefix.size(), kPrefix) == 0)
        {
            aliases[key.substr(kPrefix.size())] = strings[index + 1];
        }
    }

    return true;
}

std::string GuiFontMaterial(std::string_view font, const std::map<std::string, std::string> & aliases)
{
    // idFont.cpp's DEFAULT_FONT loads itself.
    static constexpr std::string_view kDefaultFont = "Arial_Narrow";
    std::string name(font);

    // RegisterFont's Replace( "fonts/", "" ), then each alias registers its target the same way.
    const auto StripFonts = [](std::string & value)
    {
        for (std::size_t found = value.find("fonts/"); found != std::string::npos; found = value.find("fonts/"))
        {
            value.erase(found, 6);
        }
    };

    const auto Lower = [](std::string value)
    {
        for (char & character : value)
        {
            character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
        }

        return value;
    };

    StripFonts(name);

    // A chain longer than the dictionary's few aliases would be a cycle, which id stops on.
    for (int depth = 0; depth < 16 && name != kDefaultFont; ++depth)
    {
        const auto remapped = aliases.find(Lower(name));

        if (remapped != aliases.end())
        {
            name = remapped->second;
            StripFonts(name);
            continue;
        }

        const auto wildcard = aliases.find("*");

        if (wildcard != aliases.end() && Lower(name) != Lower(wildcard->second))
        {
            name = wildcard->second;
            StripFonts(name);
            continue;
        }

        bool changed = false;

        for (char & character : name)
        {
            if (character == ' ' || character == '-')
            {
                character = '_';
                changed = true;
            }
        }

        if (!changed)
        {
            break;
        }
    }

    return "newfonts/" + Lower(name) + "/48";
}

std::string GuiMaterialName(std::string_view name)
{
    std::string canonical;

    for (const char character : name)
    {
        canonical.push_back(character == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
    }

    // id cuts at the last '.', wherever it is.
    const std::size_t dot = canonical.rfind('.');

    if (dot != std::string::npos)
    {
        canonical.resize(dot);
    }

    return canonical;
}

} // namespace assets
