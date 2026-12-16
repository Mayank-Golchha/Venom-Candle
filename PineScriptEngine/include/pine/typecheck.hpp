#pragma once

#include <memory>
#include <string>
#include <vector>

#include "pine/ast.hpp"
#include "pine/diagnostics.hpp"

namespace pine {

enum class TypeKind {
    Unknown,
    Void,
    Na,
    Int,
    Float,
    Bool,
    String,
    Color,
    Array,
    Map,
    Object,
    Enum,
    Tuple,
};

enum class Qualifier { Const = 0, Simple = 1, Series = 2 };

struct Type {
    TypeKind kind = TypeKind::Unknown;
    Qualifier qualifier = Qualifier::Series;
    std::string name;
    std::shared_ptr<Type> first;   // array element / map key
    std::shared_ptr<Type> second;  // map value
    std::vector<Type> tuple;
};

[[nodiscard]] std::string typeToString(const Type& type);

struct TypeCheckOptions {
    bool strictIdentifiers = false;
};

// Static type and qualifier checker. Unknown/na values are compatible with
// every type so partial scripts still produce useful diagnostics.
void typeCheck(Program& program, DiagnosticBag& diagnostics, TypeCheckOptions options = {});

}  // namespace pine
