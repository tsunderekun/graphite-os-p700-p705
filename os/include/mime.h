#pragma once

#include <string>

enum class FileKind { Text, Fb2, Fb2Zip, Png, Jpeg, Unknown };

FileKind mime_detect(const std::string &path);
