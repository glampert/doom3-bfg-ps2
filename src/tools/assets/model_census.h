// ================================================================================================
// File: model_census.h
// Brief: The R4 census of the retail md5 meshes and animations: what skinned batches, cooked
// vertices and quantized animations would cost across the campaign, before E2 and E4 pick formats.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <filesystem>
#include <string>

namespace assets
{

// Reads every .bmd5mesh and .bmd5anim of the retail installation 'data' (_common, _ordered and the
// campaign maps' containers; multiplayer maps are left out) and writes <output>/models.census.json
// and <output>/models.census.txt, the text also printed. Fails on any file that does not parse.
bool RunModelCensus(const std::filesystem::path & data, const std::filesystem::path & output, std::string & error);

} // namespace assets
