#pragma once

#include <string>

namespace srtgw
{
// Replaces a file as a whole: written next to it, flushed to the disk, then renamed over it. When it
// fails (a full volume for example) the old file stays and *error says why.
bool replaceFile(std::string const& path, std::string const& text, std::string* error);
} // namespace srtgw
