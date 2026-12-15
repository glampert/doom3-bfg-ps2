// ================================================================================================
// File: entity_defs.cpp
// Brief: The entityDef reader: a tokenizer for id's declaration text (quoted strings, bare words,
// braces, comments) and the inherit chain.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#include "assets/entity_defs.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <vector>

namespace assets
{
namespace
{

// A chain longer than this is a loop of "inherit" keys.
static constexpr int kMaxInheritDepth = 32;

// The declaration types the engine and the game register (lowercase), each a word that may open a
// declaration; any other first word is an entityDef's name, the default type of the def/ folder.
static constexpr const char * kDeclTypes[] = { "table", "material", "skin", "sound", "entitydef", "mapdef", "fx",
                                               "particle", "articulatedfigure", "pda", "email", "video", "audio", "model", "export" };

static std::string Lower(std::string_view text)
{
    std::string lower(text);

    for (char & character : lower)
    {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }

    return lower;
}

struct DeclToken
{
    std::string text;
    // A quoted string: a brace inside it is text.
    bool quoted = false;
};

// Quoted strings (without escapes, as id's lexer reads declarations), braces, and bare words running
// to the next space, brace or quote; comments dropped. Only an unterminated string or comment fails.
static bool TokenizeDecls(std::string_view text, std::vector<DeclToken> & tokens, std::string & error)
{
    std::size_t at = 0;

    while (at < text.size())
    {
        const char character = text[at];

        if (std::isspace(static_cast<unsigned char>(character)) != 0)
        {
            ++at;
        }
        else if (text.compare(at, 2, "//") == 0)
        {
            while (at < text.size() && text[at] != '\n')
            {
                ++at;
            }
        }
        else if (text.compare(at, 2, "/*") == 0)
        {
            const std::size_t end = text.find("*/", at + 2);

            if (end == std::string_view::npos)
            {
                error = "unterminated comment";
                return false;
            }

            at = end + 2;
        }
        else if (character == '"')
        {
            const std::size_t end = text.find('"', at + 1);

            if (end == std::string_view::npos)
            {
                error = "unterminated string";
                return false;
            }

            tokens.push_back({ std::string(text.substr(at + 1, end - at - 1)), true });
            at = end + 1;
        }
        else if (character == '{' || character == '}')
        {
            tokens.push_back({ std::string(1, character), false });
            ++at;
        }
        else
        {
            std::size_t end = at;

            while (end < text.size() && std::isspace(static_cast<unsigned char>(text[end])) == 0 && text[end] != '{' && text[end] != '}' &&
                   text[end] != '"' && text.compare(end, 2, "//") != 0 && text.compare(end, 2, "/*") != 0)
            {
                ++end;
            }

            tokens.push_back({ std::string(text.substr(at, end - at)), false });
            at = end;
        }
    }

    return true;
}

static bool IsBrace(const DeclToken & token, char brace)
{
    return !token.quoted && token.text.size() == 1 && token.text[0] == brace;
}

} // namespace

bool ParseEntityDefs(std::string_view text, EntityDefs & defs, std::string & error)
{
    std::vector<DeclToken> tokens;

    if (!TokenizeDecls(text, tokens, error))
    {
        return false;
    }

    // Past the block whose '{' is at 'at' (or at its unclosed end, which ends the file as in id's lexer).
    const auto SkipBlock = [&tokens](std::size_t at)
    {
        int depth = 0;

        do
        {
            depth += IsBrace(tokens[at], '{') ? 1 : IsBrace(tokens[at], '}') ? -1 : 0;
            ++at;
        } while (at < tokens.size() && depth > 0);

        return at;
    };

    std::size_t at = 0;

    // idDeclFile::LoadAndParse: [type] name { ... }, the type entityDef when the first word names none.
    while (at < tokens.size())
    {
        if (IsBrace(tokens[at], '{'))
        {
            at = SkipBlock(at);
            continue;
        }

        const std::string word = tokens[at].quoted ? std::string() : Lower(tokens[at].text);
        bool known = false;

        for (const char * type : kDeclTypes)
        {
            known = known || word == type;
        }

        std::string type = known ? word : "entitydef";
        at += known ? 1U : 0U;

        if (at >= tokens.size())
        {
            break;
        }

        if (IsBrace(tokens[at], '{'))
        {
            at = SkipBlock(at);
            continue;
        }

        const std::string name = Lower(tokens[at].text);
        ++at;

        if (at >= tokens.size())
        {
            break;
        }

        if (!IsBrace(tokens[at], '{'))
        {
            // id warns and goes on with the next token.
            continue;
        }

        if (type != "entitydef")
        {
            at = SkipBlock(at);
            continue;
        }

        // idDeclEntityDef::Parse: quoted key and value pairs up to the block's end.
        EntityDef def;
        ++at;

        while (at < tokens.size() && !IsBrace(tokens[at], '}'))
        {
            if (at + 1 >= tokens.size() || IsBrace(tokens[at + 1], '}'))
            {
                ++at;
                break;
            }

            // A repeated key keeps its last value, as idDict::Set does.
            def.keys[Lower(tokens[at].text)] = tokens[at + 1].text;
            at += 2;
        }

        ++at;
        defs.emplace(name, std::move(def));
    }

    return true;
}

bool ParseModelDefs(std::string_view text, ModelDefs & defs, std::string & error)
{
    std::vector<DeclToken> tokens;

    if (!TokenizeDecls(text, tokens, error))
    {
        return false;
    }

    const auto SkipBlock = [&tokens](std::size_t at)
    {
        int depth = 0;

        do
        {
            depth += IsBrace(tokens[at], '{') ? 1 : IsBrace(tokens[at], '}') ? -1 : 0;
            ++at;
        } while (at < tokens.size() && depth > 0);

        return at;
    };

    std::size_t at = 0;

    // The same walk as ParseEntityDefs: [type] name { ... }.
    while (at < tokens.size())
    {
        if (IsBrace(tokens[at], '{'))
        {
            at = SkipBlock(at);
            continue;
        }

        const std::string word = tokens[at].quoted ? std::string() : Lower(tokens[at].text);
        bool known = false;

        for (const char * type : kDeclTypes)
        {
            known = known || word == type;
        }

        const std::string type = known ? word : "entitydef";
        at += known ? 1U : 0U;

        if (at >= tokens.size())
        {
            break;
        }

        if (IsBrace(tokens[at], '{'))
        {
            at = SkipBlock(at);
            continue;
        }

        const std::string name = Lower(tokens[at].text);
        ++at;

        if (at >= tokens.size() || !IsBrace(tokens[at], '{'))
        {
            continue;
        }

        const std::size_t end = SkipBlock(at);

        if (type == "model")
        {
            // idDeclModelDef::Parse: 'mesh' and 'inherit' at the block's own depth.
            ModelDef def;
            int depth = 0;

            for (std::size_t token = at; token < end; ++token)
            {
                depth += IsBrace(tokens[token], '{') ? 1 : IsBrace(tokens[token], '}') ? -1 : 0;

                if (depth != 1 || tokens[token].quoted || token + 1 >= end)
                {
                    continue;
                }

                const std::string key = Lower(tokens[token].text);

                if (key == "mesh" || key == "inherit" || key == "skin")
                {
                    (key == "mesh" ? def.mesh : key == "inherit" ? def.inherit : def.skin) = tokens[token + 1].text;
                    ++token;
                }
                else if (key == "anim" && token + 2 < end)
                {
                    // anim NAME FILE [| FILE ...] [{ frame commands }]
                    std::size_t file = token + 2;

                    while (file < end && !IsBrace(tokens[file], '{') && !IsBrace(tokens[file], '}'))
                    {
                        const std::string value = Lower(tokens[file].text);

                        if (value.size() > 8 && value.compare(value.size() - 8, 8, ".md5anim") == 0)
                        {
                            def.anims.push_back(tokens[file].text);
                        }
                        else if (value != "|")
                        {
                            break;
                        }

                        ++file;
                    }

                    token = file - 1;
                }
            }

            defs.emplace(name, std::move(def));
        }

        at = end;
    }

    return true;
}

bool ParseDeclValues(std::string_view text, std::string_view type, const std::vector<std::string_view> & keys,
                     std::map<std::string, std::vector<std::string> > & values, std::string & error)
{
    std::vector<DeclToken> tokens;

    if (!TokenizeDecls(text, tokens, error))
    {
        return false;
    }

    const auto SkipBlock = [&tokens](std::size_t at)
    {
        int depth = 0;

        do
        {
            depth += IsBrace(tokens[at], '{') ? 1 : IsBrace(tokens[at], '}') ? -1 : 0;
            ++at;
        } while (at < tokens.size() && depth > 0);

        return at;
    };

    std::size_t at = 0;

    // The same walk as ParseEntityDefs: [type] name { ... }.
    while (at < tokens.size())
    {
        if (IsBrace(tokens[at], '{'))
        {
            at = SkipBlock(at);
            continue;
        }

        const std::string word = tokens[at].quoted ? std::string() : Lower(tokens[at].text);
        bool known = false;

        for (const char * declType : kDeclTypes)
        {
            known = known || word == declType;
        }

        const std::string found = known ? word : "entitydef";
        at += known ? 1U : 0U;

        if (at >= tokens.size())
        {
            break;
        }

        if (IsBrace(tokens[at], '{'))
        {
            at = SkipBlock(at);
            continue;
        }

        const std::string name = Lower(tokens[at].text);
        ++at;

        if (at >= tokens.size() || !IsBrace(tokens[at], '{'))
        {
            continue;
        }

        const std::size_t end = SkipBlock(at);

        if (found == type && values.count(name) == 0)
        {
            std::vector<std::string> & named = values[name];

            for (std::size_t token = at; token + 1 < end; ++token)
            {
                if (tokens[token].quoted || IsBrace(tokens[token + 1], '{') || IsBrace(tokens[token + 1], '}'))
                {
                    continue;
                }

                const std::string key = Lower(tokens[token].text);

                if (std::find(keys.begin(), keys.end(), key) != keys.end())
                {
                    named.push_back(Lower(tokens[token + 1].text));
                    ++token;
                }
            }
        }

        at = end;
    }

    return true;
}

std::string ModelMesh(const ModelDefs & models, std::string_view value)
{
    std::string name = Lower(value);

    for (int depth = 0; depth < kMaxInheritDepth; ++depth)
    {
        if (name.size() > 8 && name.compare(name.size() - 8, 8, ".md5mesh") == 0)
        {
            return name;
        }

        const auto found = models.find(name);

        if (found == models.end())
        {
            return {};
        }

        name = Lower(!found->second.mesh.empty() ? found->second.mesh : found->second.inherit);
    }

    return {};
}

std::string ModelSkin(const ModelDefs & models, std::string_view value)
{
    std::string name = Lower(value);

    for (int depth = 0; depth < kMaxInheritDepth; ++depth)
    {
        const auto found = models.find(name);

        if (found == models.end())
        {
            return {};
        }

        if (!found->second.skin.empty())
        {
            return Lower(found->second.skin);
        }

        name = Lower(found->second.inherit);
    }

    return {};
}

std::map<std::string, std::string> EntityDefKeys(const EntityDefs & defs, std::string_view className)
{
    // Parents first, so each child's keys replace theirs.
    std::vector<const EntityDef *> chain;
    std::string name = Lower(className);

    for (int depth = 0; depth < kMaxInheritDepth; ++depth)
    {
        const auto found = defs.find(name);

        if (found == defs.end())
        {
            break;
        }

        chain.push_back(&found->second);
        const auto parent = found->second.keys.find("inherit");

        if (parent == found->second.keys.end())
        {
            break;
        }

        name = Lower(parent->second);
    }

    std::map<std::string, std::string> keys;

    for (auto def = chain.rbegin(); def != chain.rend(); ++def)
    {
        for (const auto & [key, value] : (*def)->keys)
        {
            keys[key] = value;
        }
    }

    return keys;
}

void AddClassMeshes(const EntityDefs & defs, const ModelDefs & models, const std::map<std::string, std::string> & keys, std::vector<std::string> & meshes,
                    std::vector<std::string> & skins, std::vector<std::string> * rigid)
{
    std::set<std::string> visited;

    const auto AddSkin = [&skins](const std::string & skin)
    {
        if (!skin.empty() && std::find(skins.begin(), skins.end(), skin) == skins.end())
        {
            skins.push_back(skin);
        }
    };

    const auto Visit = [&](const auto & self, const std::map<std::string, std::string> & own, int depth) -> void
    {
        // def_head names the head's model (idActor::SetupHead), the rest models outright (model_tracer:
        // the projectile's model when idProjectile::Launch picks a tracer).
        for (const char * key : { "model", "model_view", "model_world", "model_gib", "model_tracer", "def_head" })
        {
            const auto found = own.find(key);
            const std::string mesh = found != own.end() ? ModelMesh(models, found->second) : std::string();
            const std::string value = found != own.end() ? Lower(found->second) : std::string();
            const bool meshModel = value.size() > 4 && (value.compare(value.size() - 4, 4, ".lwo") == 0 || value.compare(value.size() - 4, 4, ".ase") == 0);

            if (rigid != nullptr && meshModel && std::string_view(key) != "def_head" && std::find(rigid->begin(), rigid->end(), value) == rigid->end())
            {
                rigid->push_back(value);
            }

            if (!mesh.empty() && std::find(meshes.begin(), meshes.end(), mesh) == meshes.end())
            {
                meshes.push_back(mesh);
            }

            if (!mesh.empty())
            {
                AddSkin(ModelSkin(models, found->second));
            }
        }

        // The skin key and its variants the game swaps in (skin_*).
        for (const auto & [key, value] : own)
        {
            if (key.rfind("skin", 0) == 0)
            {
                AddSkin(Lower(value));
            }
        }

        if (depth >= 4)
        {
            return;
        }

        for (const auto & [key, value] : own)
        {
            const bool follows = key.rfind("def_head", 0) == 0 || key.rfind("def_attach", 0) == 0 || key.rfind("def_weapon", 0) == 0 ||
                                 key.rfind("def_projectile", 0) == 0 || key.rfind("def_drop", 0) == 0 || key.rfind("def_debris", 0) == 0 ||
                                 key == "def_ejectbrass";

            if (!follows)
            {
                continue;
            }

            const std::string className = Lower(value);

            if (!className.empty() && defs.count(className) != 0 && visited.insert(className).second)
            {
                self(self, EntityDefKeys(defs, className), depth + 1);
            }
        }
    };

    Visit(Visit, keys, 0);
}

const std::string * FindEntityDefKey(const EntityDefs & defs, std::string_view className, std::string_view key)
{
    std::string name = Lower(className);

    for (int depth = 0; depth < kMaxInheritDepth; ++depth)
    {
        const auto found = defs.find(name);

        if (found == defs.end())
        {
            return nullptr;
        }

        const auto value = found->second.keys.find(std::string(key));

        if (value != found->second.keys.end())
        {
            return &value->second;
        }

        const auto parent = found->second.keys.find("inherit");

        if (parent == found->second.keys.end())
        {
            return nullptr;
        }

        name = Lower(parent->second);
    }

    return nullptr;
}

} // namespace assets
