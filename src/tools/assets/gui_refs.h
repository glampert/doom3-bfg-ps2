// ================================================================================================
// File: gui_refs.h
// Brief: What a map's in-world GUIs (id's .gui window scripts) may draw, for the world cook to cook
// their materials into the map's D3TX: every quoted string of a GUI file (window backgrounds, the
// materials scripts set at run time) and the files it includes. The cook keeps the strings that name
// a material or an image; a string that only looks like one costs nothing.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace assets
{

struct GuiReferences
{
    // Every quoted string, in file order (escapes are not interpreted: GUI names have none).
    std::vector<std::string> strings;
    // The files '#include' names.
    std::vector<std::string> includes;
};

// Scans a .gui file: line and block comments are skipped, quoted strings and #include lines kept.
// False (with 'error') for an unterminated string or comment.
bool ScanGuiReferences(std::string_view text, GuiReferences & output, std::string & error);

// id's canonical material name for a GUI string (idDeclManagerLocal::MakeNameCanonical): lowercase,
// '/' for '\\', everything from the last '.' dropped.
std::string GuiMaterialName(std::string_view name);

// The font aliases of id's language file ("#font_<name>" "<font>" pairs), keyed by the lowercased
// name after "#font_". False (with 'error') for an unterminated string or comment.
bool ReadFontAliases(std::string_view text, std::map<std::string, std::string> & aliases, std::string & error);

// The material of the atlas id draws a GUI font's glyphs with: the name without "fonts/" (the
// render system's RegisterFont), followed through the aliases as idFont::RemapFont does, then
// LoadFont's "newfonts/<name>/48", canonical. An empty name is the default font.
std::string GuiFontMaterial(std::string_view font, const std::map<std::string, std::string> & aliases);

} // namespace assets
