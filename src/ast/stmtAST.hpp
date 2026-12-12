#pragma once

#include <vector>
#include <memory>
#include <string>
#include <llvm/IR/Value.h>

class ExprAST;
class CallExprAST;
class SafeNavExprAST;
class TypeAST;
class PatternAST;
class CaseStmtAST;
class CatchStmtAST;
class MatchCaseAST;
class CodeGenerator;

class StmtAST {
    public:
        virtual ~StmtAST() = default;
    virtual llvm::Value *codegen(CodeGenerator& generator) = 0;
};

class VarDeclStmtAST : public StmtAST {
    public:
        VarDeclStmtAST(std::unique_ptr<TypeAST> type, const std::string &name, std::unique_ptr<ExprAST> initializer)
            : type(std::move(type)), name(name), initializer(std::move(initializer)) {}
        
        const TypeAST *getType() const { return type.get(); }
        const std::string &getName() const { return name; }
        ExprAST *getInitializer() const { return initializer.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;
        
    private:
        std::unique_ptr<TypeAST> type;
        std::string name;
        std::unique_ptr<ExprAST> initializer;
};

// `name = value;`, or `object.name = value;` for a field of the object
// `object`, or a static field when `object` names a class. `object` is null
// without one.
class AssignmentStmtAST : public StmtAST {
    public:
        AssignmentStmtAST(std::unique_ptr<ExprAST> object, const std::string &name, std::unique_ptr<ExprAST> value);
        ~AssignmentStmtAST() override;

        ExprAST *getObject() const { return object.get(); }
        const std::string &getName() const { return name; }
        ExprAST *getValue() const { return value.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;
        
    private:
        std::unique_ptr<ExprAST> object;
        std::string name;
        std::unique_ptr<ExprAST> value;
};

class IfStmtAST : public StmtAST {
    public:
        IfStmtAST(std::unique_ptr<ExprAST> condition, 
                  std::unique_ptr<StmtAST> thenStmt,
                  std::unique_ptr<StmtAST> elseStmt = nullptr)
            : condition(std::move(condition)), thenStmt(std::move(thenStmt)), elseStmt(std::move(elseStmt)) {}
        
        ExprAST *getCondition() const { return condition.get(); }
        StmtAST *getThenStmt() const { return thenStmt.get(); }
        StmtAST *getElseStmt() const { return elseStmt.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;
        
    private:
        std::unique_ptr<ExprAST> condition;
        std::unique_ptr<StmtAST> thenStmt;
        std::unique_ptr<StmtAST> elseStmt;
};

class WhileStmtAST : public StmtAST {
    public:
        WhileStmtAST(std::unique_ptr<ExprAST> condition, std::unique_ptr<StmtAST> body)
            : condition(std::move(condition)), body(std::move(body)) {}
        
        ExprAST *getCondition() const { return condition.get(); }
        StmtAST *getBody() const { return body.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;
        
    private:
        std::unique_ptr<ExprAST> condition;
        std::unique_ptr<StmtAST> body;
};

class BlockStmtAST : public StmtAST {
    public:
        BlockStmtAST(std::vector<std::unique_ptr<StmtAST>> statements)
            : statements(std::move(statements)) {}
        
        const std::vector<std::unique_ptr<StmtAST>> &getStatements() const { return statements; }
        llvm::Value *codegen(CodeGenerator& generator) override;
        
    private:
        std::vector<std::unique_ptr<StmtAST>> statements;
};

// `DefaultLogger.log(value);` and its debug, warn and error variants.
class PrintStmtAST : public StmtAST {
    public:
        enum Level { LOG, DEBUG, WARN, ERROR };

        PrintStmtAST(Level level, std::unique_ptr<ExprAST> value)
            : level(level), value(std::move(value)) {}

        Level getLevel() const { return level; }
        ExprAST *getValue() const { return value.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        Level level;
        std::unique_ptr<ExprAST> value;
};

class IndexAssignStmtAST : public StmtAST {
    public:
        IndexAssignStmtAST(std::unique_ptr<ExprAST> operand,
                           std::unique_ptr<ExprAST> index,
                           std::unique_ptr<ExprAST> value)
            : operand(std::move(operand)), index(std::move(index)), value(std::move(value)) {}

        ExprAST* getOperand() const { return operand.get(); }
        ExprAST* getIndex() const { return index.get(); }
        ExprAST* getValue() const { return value.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::unique_ptr<ExprAST> operand;
        std::unique_ptr<ExprAST> index;
        std::unique_ptr<ExprAST> value;
};


class DoWhileStmtAST : public StmtAST {
    public:
        DoWhileStmtAST(std::unique_ptr<StmtAST> body, std::unique_ptr<ExprAST> condition)
            : body(std::move(body)), condition(std::move(condition)) {}

        StmtAST *getBody() const { return body.get(); }
        ExprAST *getCondition() const { return condition.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::unique_ptr<StmtAST> body;
        std::unique_ptr<ExprAST> condition;
};

// C-style `for (init; condition; update) body`. Each of init, condition and
// update may be omitted (nullptr); a missing condition means "always true".
class ForStmtAST : public StmtAST {
    public:
        ForStmtAST(std::unique_ptr<StmtAST> init,
                   std::unique_ptr<ExprAST> condition,
                   std::unique_ptr<StmtAST> update,
                   std::unique_ptr<StmtAST> body)
            : init(std::move(init)), condition(std::move(condition)), update(std::move(update)), body(std::move(body)) {}

        StmtAST *getInit() const { return init.get(); }
        ExprAST *getCondition() const { return condition.get(); }
        StmtAST *getUpdate() const { return update.get(); }
        StmtAST *getBody() const { return body.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::unique_ptr<StmtAST> init;
        std::unique_ptr<ExprAST> condition;
        std::unique_ptr<StmtAST> update;
        std::unique_ptr<StmtAST> body;
};

// `for (T name : start..end) body`, or `start..=end` to include `end`.
// The range is loop syntax, not a value: it compiles to a counting loop over an
// integer type. Both bounds are evaluated once; `end < start` runs zero times.
class RangeForStmtAST : public StmtAST {
    public:
        RangeForStmtAST(std::unique_ptr<TypeAST> type,
                        const std::string &name,
                        std::unique_ptr<ExprAST> start,
                        std::unique_ptr<ExprAST> end,
                        bool inclusive,
                        std::unique_ptr<StmtAST> body)
            : type(std::move(type)), name(name), start(std::move(start)), end(std::move(end)),
              inclusive(inclusive), body(std::move(body)) {}

        const TypeAST *getType() const { return type.get(); }
        const std::string &getName() const { return name; }
        ExprAST *getStart() const { return start.get(); }
        ExprAST *getEnd() const { return end.get(); }
        bool isInclusive() const { return inclusive; }
        StmtAST *getBody() const { return body.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::unique_ptr<TypeAST> type;
        std::string name;
        std::unique_ptr<ExprAST> start;
        std::unique_ptr<ExprAST> end;
        bool inclusive;
        std::unique_ptr<StmtAST> body;
};

// `for (T name : xs) body` over an array, or over a `str` by character.
// Built into the syntax as a counting loop over the indices; the length is
// read once, before the first pass.
class ForEachStmtAST : public StmtAST {
    public:
        ForEachStmtAST(std::unique_ptr<TypeAST> type,
                       const std::string &name,
                       std::unique_ptr<ExprAST> iterable,
                       std::unique_ptr<StmtAST> body)
            : type(std::move(type)), name(name), iterable(std::move(iterable)), body(std::move(body)) {}

        const TypeAST *getType() const { return type.get(); }
        const std::string &getName() const { return name; }
        ExprAST *getIterable() const { return iterable.get(); }
        StmtAST *getBody() const { return body.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::unique_ptr<TypeAST> type;
        std::string name;
        std::unique_ptr<ExprAST> iterable;
        std::unique_ptr<StmtAST> body;
};

// One group of `case X:` / `default:` labels followed by the statements they
// run. Execution falls through into the next section unless it hits `break`.
struct SwitchSectionAST {
    std::vector<std::unique_ptr<ExprAST>> labels;
    bool isDefault = false;
    std::vector<std::unique_ptr<StmtAST>> statements;
};

class SwitchStmtAST : public StmtAST {
    public:
        SwitchStmtAST(std::unique_ptr<ExprAST> subject, std::vector<SwitchSectionAST> sections)
            : subject(std::move(subject)), sections(std::move(sections)) {}

        ExprAST *getSubject() const { return subject.get(); }
        const std::vector<SwitchSectionAST> &getSections() const { return sections; }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::unique_ptr<ExprAST> subject;
        std::vector<SwitchSectionAST> sections;
};

// `return;` or `return value;`. `value` is null without one.
class ReturnStmtAST : public StmtAST {
    public:
        ReturnStmtAST(std::unique_ptr<ExprAST> value) : value(std::move(value)) {}

        ExprAST *getValue() const { return value.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::unique_ptr<ExprAST> value;
};

// A method call used as a statement, `name(args);`: its result, if any, is
// discarded.
class CallStmtAST : public StmtAST {
    public:
        CallStmtAST(std::unique_ptr<CallExprAST> call);
        ~CallStmtAST() override;

        CallExprAST &getCall() const { return *call; }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::unique_ptr<CallExprAST> call;
};

// `operand?.method(args);`: calls the method unless `operand` is null.
class SafeCallStmtAST : public StmtAST {
    public:
        SafeCallStmtAST(std::unique_ptr<SafeNavExprAST> call);
        ~SafeCallStmtAST() override;

        SafeNavExprAST &getCall() const { return *call; }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::unique_ptr<SafeNavExprAST> call;
};

// `super(args);`: runs the superclass's constructor. Only the first statement
// of a constructor.
class SuperCallStmtAST : public StmtAST {
    public:
        SuperCallStmtAST(std::vector<std::unique_ptr<ExprAST>> args);
        ~SuperCallStmtAST() override;

        const std::vector<std::unique_ptr<ExprAST>> &getArgs() const { return args; }
        llvm::Value *codegen(CodeGenerator& generator) override;

    private:
        std::vector<std::unique_ptr<ExprAST>> args;
};

class BreakStmtAST : public StmtAST {
    public:
        llvm::Value *codegen(CodeGenerator& generator) override;
};

class ContinueStmtAST : public StmtAST {
    public:
        llvm::Value *codegen(CodeGenerator& generator) override;
};
