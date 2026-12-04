// ================================================================================================
// File: scan_floats.h
// Brief: sscanf's "%f %f ..." and "%f,%f,..." for id's vector, angle, matrix and GUI value parsers,
// without newlib's scanf (about 10 KB of code nothing else needs). It converts as newlib's %f does
// (strtod, then float), and like sscanf stops at the first field that does not convert, leaving
// that output and the ones after it untouched. Header-only: idlib, the GUI and the game read it.
// This source code is released under the GNU GPL-3.0-or-later license.
// ================================================================================================

#pragma once

#include <cctype>
#include <cstdlib>
#include <type_traits>

namespace ps2
{

// Reads up to count floats into values. A space separator matches any run of whitespace, as a
// space in a scanf format does; any other must follow the previous value directly. Returns how
// many values it stored.
inline int ScanFloatList(const char * text, char separator, float * const * values, int count)
{
    const char * cursor = text;
    for (int i = 0; i < count; i++)
    {
        if (i > 0)
        {
            if (separator == ' ')
            {
                while (std::isspace(static_cast<unsigned char>(*cursor)))
                {
                    cursor++;
                }
            }
            else
            {
                if (*cursor != separator)
                {
                    return i;
                }

                cursor++;
            }
        }

        // strtod skips leading whitespace, as %f does.
        char * end = nullptr;
        const double value = std::strtod(cursor, &end);
        if (end == cursor)
        {
            return i;
        }

        *values[i] = static_cast<float>(value);
        cursor = end;
    }

    return count;
}

// ScanFloats(text, ' ', &x, &y, &z) reads what sscanf(text, "%f %f %f", &x, &y, &z) does.
template <typename... Floats>
inline int ScanFloats(const char * text, char separator, Floats *... values)
{
    static_assert((std::is_same_v<Floats, float> && ...), "ScanFloats reads floats");
    float * const outputs[] = {values...};
    return ScanFloatList(text, separator, outputs, static_cast<int>(sizeof...(values)));
}

} // namespace ps2
