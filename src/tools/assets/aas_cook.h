// ================================================================================================
// File: aas_cook.h
// Brief: Cook an .aas file's text into a D3AS file (src/ps2/game/aas_format.h), which the PS2
// streams into idAASFileLocal's lists without its lexer. The parse follows idAASFileLocal::Load
// token for token; its numbers are read to the nearest float, as id's PC parse in doubles did. A
// D3AS file also reads back into the same tables, for the section cook to cut and write again.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include "ps2/game/aas_format.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace assets
{

// The file as idAASFileLocal holds it after the text parse, in the format's records.
struct AasFile
{
    std::uint32_t crc = 0;
    ps2::game::aas::Settings settings{};
    std::string fileExtension = "aas48";
    std::vector<ps2::game::aas::Plane> planes;
    std::vector<ps2::game::aas::Vertex> vertices;
    std::vector<ps2::game::aas::Edge> edges;
    std::vector<std::int32_t> edgeIndex;
    std::vector<ps2::game::aas::Face> faces;
    std::vector<std::int32_t> faceIndex;
    std::vector<ps2::game::aas::Area> areas;
    std::vector<ps2::game::aas::Node> nodes;
    std::vector<ps2::game::aas::Portal> portals;
    std::vector<std::int32_t> portalIndex;
    std::vector<ps2::game::aas::Cluster> clusters;
    std::vector<ps2::game::aas::Reach> reaches;
    // The special reachabilities' pairs, in reachability order.
    std::vector<std::pair<std::string, std::string> > pairs;
};

// The D3AS bytes for an .aas file's text, checked with the target's own validator; 'geometryCrc'
// receives the CRC its header names.
bool CookAas(std::string_view text, std::vector<std::uint8_t> & output, std::uint32_t & geometryCrc, std::string & error);

// A D3AS file's tables, after the target's validator takes it.
bool ReadD3as(std::span<const std::uint8_t> data, AasFile & output, std::string & error);

// The D3AS bytes for 'file' (strings stored once, the file extension first), checked with the
// target's validator: a cooked file reads back and writes again byte for byte.
bool WriteD3as(const AasFile & file, std::vector<std::uint8_t> & output, std::string & error);

} // namespace assets
