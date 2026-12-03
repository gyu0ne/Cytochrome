#pragma once

#include "include/cef_parser.h"

#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace debug_bundle {
using Files = std::vector<std::pair<std::string, CefRefPtr<CefValue>>>;

inline void Append(std::string& out, std::uint32_t value, int bytes) {
  for (int i = 0; i < bytes; ++i) {
    out += static_cast<char>(value & 255);
    value >>= 8;
  }
}
inline std::uint32_t Crc32(const std::string& bytes) {
  std::uint32_t crc = 0xffffffffu;
  for (const unsigned char byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
  }
  return ~crc;
}

// Small diagnostic JSON files use the standard ZIP stored method.
inline std::string Zip(const Files& files) {
  std::string archive, directory;
  for (const auto& [name, value] : files) {
    const auto bytes = CefWriteJSON(value, JSON_WRITER_PRETTY_PRINT).ToString();
    if (bytes.empty())
      return {};
    const auto offset = static_cast<std::uint32_t>(archive.size());
    const auto size = static_cast<std::uint32_t>(bytes.size());
    const auto name_size = static_cast<std::uint32_t>(name.size());
    const auto crc = Crc32(bytes);
    std::string header;
    Append(header, 20, 2);
    Append(header, 0, 2); // Flags.
    Append(header, 0, 2); // Stored.
    Append(header, 0, 2);
    Append(header, 33, 2); // ZIP epoch, 1980-01-01.
    Append(header, crc, 4);
    Append(header, size, 4);
    Append(header, size, 4);
    Append(header, name_size, 2);
    Append(header, 0, 2);
    Append(archive, 0x04034b50, 4);
    archive += header + name + bytes;
    Append(directory, 0x02014b50, 4);
    Append(directory, 20, 2);
    directory += header;
    Append(directory, 0, 2); // Comment.
    Append(directory, 0, 2); // Disk.
    Append(directory, 0, 2); // Internal attributes.
    Append(directory, 0, 4); // External attributes.
    Append(directory, offset, 4);
    directory += name;
  }
  const auto directory_offset = static_cast<std::uint32_t>(archive.size());
  archive += directory;
  const auto count = static_cast<std::uint32_t>(files.size());
  Append(archive, 0x06054b50, 4);
  Append(archive, 0, 4);
  Append(archive, count, 2);
  Append(archive, count, 2);
  Append(archive, static_cast<std::uint32_t>(directory.size()), 4);
  Append(archive, directory_offset, 4);
  Append(archive, 0, 2);
  return archive;
}

inline bool Write(const std::filesystem::path& target, const Files& files) {
  const auto bytes = Zip(files);
  if (bytes.empty())
    return false;
  wchar_t temporary[MAX_PATH]{};
  if (!GetTempFileNameW(target.parent_path().c_str(), L"fbd", 0, temporary))
    return false;
  std::ofstream file(std::filesystem::path(temporary), std::ios::binary | std::ios::trunc);
  file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  file.close();
  if (file && MoveFileExW(temporary, target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    return true;
  DeleteFileW(temporary);
  return false;
}
}  // namespace debug_bundle
