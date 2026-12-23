#pragma once
#include <span>
#include <string_view>
#include <utility>
using Asset = std::pair<std::string_view, std::string_view>;
std::span<const Asset> resources();
