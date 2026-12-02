// ================================================================================================
// File: entity_defs.h
// Brief: Read the entityDef declarations of Doom 3's .def files: each class's own pairs and its
// parent, enough for the host cooks to ask what a map entity's class sets (whether it has a model)
// without id's declaration manager. Other declarations in the files are skipped whole.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <map>
#include <string>
#include <string_view>

namespace assets
{

// Class names and keys lowercase (id's declarations and dicts ignore case); values keep their text.
struct EntityDef
{
    std::map<std::string, std::string> keys;
};

using EntityDefs = std::map<std::string, EntityDef>;

// Adds every entityDef of a .def file's text as idDeclFile::LoadAndParse finds them: an unclosed
// block runs to the end of the file, swallowing what follows (a retail export block does). A class
// defined twice keeps its first definition. False with 'error' set for an unterminated string or
// comment.
bool ParseEntityDefs(std::string_view text, EntityDefs & defs, std::string & error);

// The value 'key' (lowercase) takes for 'className': the class's own, else its parents' through
// "inherit". Null when no class in the chain sets it, or the class is unknown.
const std::string * FindEntityDefKey(const EntityDefs & defs, std::string_view className, std::string_view key);

// Adds to 'keys' every key 'className' and its parents set that 'keys' lacks (a spawn's own values
// override its class's, a class's its parents'). Nothing for an unknown class.
void CollectEntityDefKeys(const EntityDefs & defs, std::string_view className, std::map<std::string, std::string> & keys);

} // namespace assets
