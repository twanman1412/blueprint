#pragma once

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "../ast/commonAST.hpp"
#include "../ast/stmtAST.hpp"

// The fields among `required` that some path through a constructor body can
// leave unassigned, at a `return` or at the end of the body. A field counts as
// assigned by `this.field = value;`, and by `field = value;` where no
// parameter or local variable of the same name hides it. Loop bodies other
// than a do-while's may not run, and conditions are not evaluated, so
// `while (true)` is treated like any loop.
// Methods called by the constructor never count: they may not assign.
std::set<std::string> findUnassignedFields(const std::vector<std::unique_ptr<StmtAST>>& body,
                                           const std::vector<std::unique_ptr<TypedIdentifierAST>>& params,
                                           const std::set<std::string>& required);
