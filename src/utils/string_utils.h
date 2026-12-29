/**
 * string_utils.h - String utility functions
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include "utils/psram_alloc.h"

namespace UI {
namespace StringUtils {

void trim(P::String& s);
P::String trimmed(std::string_view sv);

void toLower(P::String& s);
P::String toLowerCopy(std::string_view sv);

bool contains(std::string_view s, char c);
bool contains(std::string_view haystack, std::string_view needle);

bool toBool(const char* s);
bool toBool(std::string_view sv);

bool equals(const char* a, const char* b);
bool equals(std::string_view a, const char* b);
bool equalsIgnoreCase(std::string_view a, std::string_view b);

void appendUtf8(P::String& out, uint32_t cp);
enum class EntityContext { App, Text, Attribute };
const char* decodeEntity(const char* p, const char* end, P::String& out, EntityContext context = EntityContext::Text);
P::String decodeEntities(const P::String& s, EntityContext context = EntityContext::App);

// n in decimal at the end of s, without printf: printf's formatter takes a kilobyte of stack and
// more, and pages are built deep in it (the watch's loop task has 8 KB: sim/sim_stack.h)
void appendInt(P::String& s, long n);

} // namespace StringUtils
} // namespace UI
