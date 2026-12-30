// The game's objects by kind, and how the game knows a model.
#pragma once
#include "common.h"

struct PropGroup { const char* name; int first, count; };
constexpr int kPropGroupCount = 19, kPropCount = 4773;
extern const PropGroup kPropGroups[kPropGroupCount];
extern const char* const kProps[kPropCount];
uint64_t modelHash(const std::string& name);  // of the lower-case name
std::string propTitle(const std::string& name);  // prop_am_barrel_wood_01a: Barrel Wood 01A
std::vector<int> findProps(const std::string& words);  // those with every word in their name
uint64_t typedModel(const std::string& text);  // a name or 0x..., 0: neither
