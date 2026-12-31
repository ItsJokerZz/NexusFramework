#pragma once

struct package_file
{
  std::string content_id, version;
  uint64_t declared = 0, actual = 0;

  std::string title() const;
};

package_file read_package_file(const std::string &path);

std::vector<int> version_parts(const std::string &text);

std::string installed_title_version(const std::string &title);
