#include "DefiniteAssignment.hpp"

#include <algorithm>
#include <iterator>

#include "../ast/exprAST.hpp"

namespace {

// The fields assigned on every path that reaches a point of the body. A point
// no path reaches (after `return`, `break` or `continue`) has every field
// assigned, so merging it with another path changes nothing.
struct Flow {
    bool reachable = true;
    std::set<std::string> assigned;
};

Flow merge(const Flow& a, const Flow& b) {
    if (!a.reachable) {
        return b;
    }
    if (!b.reachable) {
        return a;
    }
    Flow merged;
    std::set_intersection(a.assigned.begin(), a.assigned.end(), b.assigned.begin(), b.assigned.end(),
                          std::inserter(merged.assigned, merged.assigned.begin()));
    return merged;
}

Flow unreachable() {
    Flow flow;
    flow.reachable = false;
    return flow;
}

class Analysis {
public:
    explicit Analysis(const std::set<std::string>& required) : required(required) {}

    // Follows `statement` from `in`. `locals` are the variables in scope,
    // which hide fields; a declaration adds to them. As in the code generator,
    // blocks, branches, loop bodies and switch bodies end the scope of the
    // variables declared in them.
    Flow run(const StmtAST& statement, const Flow& in, std::set<std::string>& locals) {
        if (!in.reachable) {
            return in;
        }

        if (const auto* declaration = dynamic_cast<const VarDeclStmtAST*>(&statement)) {
            locals.insert(declaration->getName());
            return in;
        }
        if (const auto* assignment = dynamic_cast<const AssignmentStmtAST*>(&statement)) {
            Flow out = in;
            const ExprAST* object = assignment->getObject();
            if (object ? dynamic_cast<const ThisExprAST*>(object) != nullptr : !locals.count(assignment->getName())) {
                out.assigned.insert(assignment->getName());
            }
            return out;
        }
        if (const auto* block = dynamic_cast<const BlockStmtAST*>(&statement)) {
            std::set<std::string> blockLocals = locals;
            return runSequence(block->getStatements(), in, blockLocals);
        }
        if (const auto* ifStatement = dynamic_cast<const IfStmtAST*>(&statement)) {
            const Flow thenFlow = runInScope(*ifStatement->getThenStmt(), in, locals);
            const Flow elseFlow = ifStatement->getElseStmt() ? runInScope(*ifStatement->getElseStmt(), in, locals) : in;
            return merge(thenFlow, elseFlow);
        }
        if (const auto* whileStatement = dynamic_cast<const WhileStmtAST*>(&statement)) {
            return runLoop(*whileStatement->getBody(), in, locals, false);
        }
        if (const auto* doWhile = dynamic_cast<const DoWhileStmtAST*>(&statement)) {
            return runLoop(*doWhile->getBody(), in, locals, true);
        }
        if (const auto* forStatement = dynamic_cast<const ForStmtAST*>(&statement)) {
            std::set<std::string> loopLocals = locals;
            const Flow afterInit = forStatement->getInit() ? run(*forStatement->getInit(), in, loopLocals) : in;
            return runLoop(*forStatement->getBody(), afterInit, loopLocals, false);
        }
        if (const auto* rangeFor = dynamic_cast<const RangeForStmtAST*>(&statement)) {
            std::set<std::string> loopLocals = locals;
            loopLocals.insert(rangeFor->getName());
            return runLoop(*rangeFor->getBody(), in, loopLocals, false);
        }
        if (const auto* forEach = dynamic_cast<const ForEachStmtAST*>(&statement)) {
            std::set<std::string> loopLocals = locals;
            loopLocals.insert(forEach->getName());
            return runLoop(*forEach->getBody(), in, loopLocals, false);
        }
        if (const auto* switchStatement = dynamic_cast<const SwitchStmtAST*>(&statement)) {
            return runSwitch(*switchStatement, in, locals);
        }
        if (dynamic_cast<const ReturnStmtAST*>(&statement)) {
            exit(in);
            return unreachable();
        }
        if (dynamic_cast<const BreakStmtAST*>(&statement)) {
            if (!breakTargets.empty()) {
                breakTargets.back()->push_back(in);
            }
            return unreachable();
        }
        if (dynamic_cast<const ContinueStmtAST*>(&statement)) {
            if (!continueTargets.empty()) {
                continueTargets.back()->push_back(in);
            }
            return unreachable();
        }
        // Calls, logging and array element assignments assign no field.
        return in;
    }

    // Records the fields still unassigned where the constructor returns.
    void exit(const Flow& flow) {
        if (!flow.reachable) {
            return;
        }
        for (const std::string& field : required) {
            if (!flow.assigned.count(field)) {
                unassigned.insert(field);
            }
        }
    }

    Flow runSequence(const std::vector<std::unique_ptr<StmtAST>>& statements, const Flow& in,
                     std::set<std::string>& locals) {
        Flow flow = in;
        for (const auto& statement : statements) {
            flow = run(*statement, flow, locals);
        }
        return flow;
    }

    std::set<std::string> unassigned;

private:
    const std::set<std::string>& required;
    std::vector<std::vector<Flow>*> breakTargets;
    std::vector<std::vector<Flow>*> continueTargets;

    // A statement in a scope of its own, like a branch or a loop body.
    Flow runInScope(const StmtAST& statement, const Flow& in, const std::set<std::string>& locals) {
        std::set<std::string> scopeLocals = locals;
        return run(statement, in, scopeLocals);
    }

    // A loop leaves with the flow of a skipped body (unless the body always
    // runs first, as in a do-while) or of a `break`. Its variables end with it.
    Flow runLoop(const StmtAST& body, const Flow& in, const std::set<std::string>& locals, bool bodyRunsFirst) {
        std::vector<Flow> breaks;
        std::vector<Flow> continues;
        breakTargets.push_back(&breaks);
        continueTargets.push_back(&continues);
        Flow bodyEnd = runInScope(body, in, locals);
        breakTargets.pop_back();
        continueTargets.pop_back();

        Flow out = in;
        if (bodyRunsFirst) {
            for (const Flow& continued : continues) {
                bodyEnd = merge(bodyEnd, continued);
            }
            out = bodyEnd;
        }
        for (const Flow& broken : breaks) {
            out = merge(out, broken);
        }
        return out;
    }

    // Each section is entered from its labels or by falling through from the
    // section before it. Without a default, no section may run.
    Flow runSwitch(const SwitchStmtAST& node, const Flow& in, const std::set<std::string>& outerLocals) {
        std::set<std::string> locals = outerLocals; // the sections share one scope
        std::vector<Flow> breaks;
        breakTargets.push_back(&breaks);
        Flow fallThrough = unreachable();
        bool hasDefault = false;
        for (const SwitchSectionAST& section : node.getSections()) {
            hasDefault = hasDefault || section.isDefault;
            fallThrough = runSequence(section.statements, merge(in, fallThrough), locals);
        }
        breakTargets.pop_back();

        Flow out = fallThrough;
        for (const Flow& broken : breaks) {
            out = merge(out, broken);
        }
        return hasDefault ? out : merge(out, in);
    }
};

}

std::set<std::string> findUnassignedFields(const std::vector<std::unique_ptr<StmtAST>>& body,
                                           const std::vector<std::unique_ptr<TypedIdentifierAST>>& params,
                                           const std::set<std::string>& required) {
    Analysis analysis(required);
    std::set<std::string> locals;
    for (const auto& param : params) {
        locals.insert(param->getName());
    }
    analysis.exit(analysis.runSequence(body, Flow(), locals));
    return analysis.unassigned;
}
