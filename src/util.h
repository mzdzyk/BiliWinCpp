#pragma once

#include <cstdint>
#include <string>

namespace biliwin {

std::wstring Utf8ToWide(const std::string& text);
std::string WideToUtf8(const std::wstring& text);

std::string UrlEncode(const std::string& raw);
std::string HtmlUnescape(std::string text);
std::string StripHtmlTags(std::string text);
std::string Trim(const std::string& text);

std::wstring SanitizeFileName(const std::wstring& name);
std::wstring GetExeDir();
std::wstring DefaultDownloadDir();
// 目录是否存在且可写（不存在时会尝试创建）
bool DirWritable(const std::wstring& dir);
bool FindFfmpeg(std::wstring& outPath);
std::wstring FormatBytes(uint64_t bytes);
std::wstring FormatDuration(int seconds);

} // namespace biliwin
