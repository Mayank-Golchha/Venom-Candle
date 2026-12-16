#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "pine/engine.hpp"

namespace pine {

[[nodiscard]] bool isBuiltinFunction(std::string_view name);
[[nodiscard]] bool lookupBuiltinConstant(const std::string& name, const Engine& engine, Value& out);

Value invokeBuiltin(Engine& engine, const std::string& name, const Expr& call,
                    const std::vector<Value>& positional,
                    const std::unordered_map<std::string, Value>& named);

}  // namespace pine
