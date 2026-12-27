#pragma once

#include "lute/options.h"

#include <optional>
#include <string>
#include <string_view>

std::optional<std::string> getBuiltinBytecode(std::string_view path, std::string_view source, const Luau::CompileOptions& options);
