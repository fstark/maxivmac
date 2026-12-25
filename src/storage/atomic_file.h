/* Replace a host file's contents in one step.

   The new contents go to a temporary file next to it, which then takes its
   name.  If the disk fills up or the program dies half way, the old file is
   still there, complete. */
#pragma once

#include <filesystem>
#include <string_view>
#include <system_error>

namespace storage
{

// Keeps the file's permissions, extended attributes and creation date, and
// follows symbolic links.  Creates the file if it does not exist.
std::error_code ReplaceFile(const std::filesystem::path &path, std::string_view contents);

} // namespace storage
