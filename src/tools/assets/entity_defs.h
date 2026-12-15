// ================================================================================================
// File: entity_defs.h
// Brief: Read the entityDef and model declarations of Doom 3's .def files: each class's own pairs and
// its parent, and each modelDef's mesh and parent, enough for the host cooks to ask what a map
// entity's class sets (whether it has a model, which md5 meshes it draws) without id's declaration
// manager. Other declarations in the files are skipped whole.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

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

// Every key 'className' sets, its own over its parents' (lowercase keys); empty for an unknown class.
std::map<std::string, std::string> EntityDefKeys(const EntityDefs & defs, std::string_view className);

// A model declaration (idDeclModelDef): its mesh and parent, as the file spells them.
struct ModelDef
{
    std::string mesh;
    std::string inherit;
    std::string skin;
    // Every 'anim' line's md5anim files (one, or several joined by '|'), as written.
    std::vector<std::string> anims;
};

// Names lowercase.
using ModelDefs = std::map<std::string, ModelDef>;

// Adds every model declaration of a .def file's text (as ParseEntityDefs finds declarations): the
// mesh, inherit and skin words of its block; anims, channels and their frame blocks are skipped.
bool ParseModelDefs(std::string_view text, ModelDefs & defs, std::string & error);

// Adds, for every declaration of 'type' (lowercase: "particle", "fx") in a declaration file's text (as
// ParseEntityDefs finds declarations), the word after each of 'keys' (lowercase) anywhere in its block:
// a particle system's stage materials ("material"), an fx's models and particles ("model", "particle").
// Names and values lowercase; a declaration defined twice keeps its first.
bool ParseDeclValues(std::string_view text, std::string_view type, const std::vector<std::string_view> & keys,
                     std::map<std::string, std::vector<std::string> > & values, std::string & error);

// The md5 mesh (lowercase) a model value draws: the value itself when it names an .md5mesh, else the
// mesh of the modelDef it names, through its parents; empty for anything else (a brush model, an
// .lwo or .ase, a particle).
std::string ModelMesh(const ModelDefs & models, std::string_view value);

// The skin a model value draws with (idDeclModelDef's default skin), through its parents; empty when
// none sets one.
std::string ModelSkin(const ModelDefs & models, std::string_view value);

// The md5 meshes a class draws and those of the classes it names to draw with it, as the game spawns
// them: its model, view, world and gib models (model, model_view, model_world, model_gib: the skeleton a
// gibbed body becomes), its head (def_head names the head's model) and, through the classes in its
// def_attach*, def_weapon*, def_projectile*, def_drop* (gib pieces, dropped items and articulated
// figures), def_debris* and def_ejectBrass keys, theirs. 'keys' overrides the class's own (a map
// entity's). Adds them to 'meshes' (lowercase, each once), and to 'skins' the skins they may draw with:
// their models' default skins and every skin* key's value. With 'rigid', the mesh models (.lwo, .ase,
// lowercase, each once) those classes draw join it: the game spawns them in play.
void AddClassMeshes(const EntityDefs & defs, const ModelDefs & models, const std::map<std::string, std::string> & keys, std::vector<std::string> & meshes,
                    std::vector<std::string> & skins, std::vector<std::string> * rigid = nullptr);

} // namespace assets
