#pragma once

void hash_file(file_job &job);
void extract_zip(file_job &job, bool overwrite);
void download_url(file_job &job);
bool safe_entry_name(const std::string &name);
