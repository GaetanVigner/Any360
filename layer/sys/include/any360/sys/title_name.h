// The title's display name as its executable carries it: the SPA, an XDBF database every Xbox 360 executable holds as
// the resource named after its title id ("%08X"), whose string 0x8000 in the default language is the name the
// dashboard showed ("Test Drive Unlimited"). Read from the loaded image, so every title has it with no configuration;
// tools/title_metadata.py reads the same resource from the file for a title's bundle.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "any360/sys/guest.h"

namespace any360::sys {

// The title string (id 0x8000) of an XDBF database, in its default language (the XSTC section; English when it has
// none), UTF-8 as stored. Empty when the bytes are not an XDBF database, have no such string or run past `size`.
std::string XdbfTitleName(const uint8_t* data, size_t size);

// The SPA of the executable loaded at `xex_header`: the resource named after `title_id`, as its guest address and size.
// {0, 0} when the image has no such resource.
std::pair<uint32_t, uint32_t> XexSpa(Guest g, uint32_t xex_header, uint32_t title_id);

// The display name in the SPA of the executable loaded at `xex_header` (its XEX2 header in guest memory): the
// resource named after `title_id`, read with XdbfTitleName. Empty when the image has no such resource.
std::string XexTitleName(Guest g, uint32_t xex_header, uint32_t title_id);

// The title image (image id 0x8000, the icon the dashboard showed: a PNG file, the one tools/title_metadata.py writes to
// a bundle's icons/title.png) of an XDBF database. Empty when the bytes are not an XDBF database, have no such image,
// the image is not a PNG file or runs past `size`.
std::vector<uint8_t> XdbfTitleImage(const uint8_t* data, size_t size);
// The title image in the SPA of the executable loaded at `xex_header`, read with XdbfTitleImage.
std::vector<uint8_t> XexTitleImage(Guest g, uint32_t xex_header, uint32_t title_id);

}  // namespace any360::sys
