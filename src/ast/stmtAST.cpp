#include "stmtAST.hpp"

#include "exprAST.hpp"
#include "../codegen/CodeGenerator.hpp"

llvm::Value *VarDeclStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

AssignmentStmtAST::AssignmentStmtAST(std::unique_ptr<ExprAST> object, const std::string &name, std::unique_ptr<ExprAST> value)
    : object(std::move(object)), name(name), value(std::move(value)) {}
AssignmentStmtAST::~AssignmentStmtAST() = default;

llvm::Value *AssignmentStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *IfStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *WhileStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *BlockStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *PrintStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *IndexAssignStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *DoWhileStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *ForStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *RangeForStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *ForEachStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *SwitchStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *BreakStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *ContinueStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

llvm::Value *ReturnStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

CallStmtAST::CallStmtAST(std::unique_ptr<CallExprAST> call) : call(std::move(call)) {}
CallStmtAST::~CallStmtAST() = default;

llvm::Value *CallStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

SafeCallStmtAST::SafeCallStmtAST(std::unique_ptr<SafeNavExprAST> call) : call(std::move(call)) {}
SafeCallStmtAST::~SafeCallStmtAST() = default;

llvm::Value *SafeCallStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}

SuperCallStmtAST::SuperCallStmtAST(std::vector<std::unique_ptr<ExprAST>> args) : args(std::move(args)) {}
SuperCallStmtAST::~SuperCallStmtAST() = default;

llvm::Value *SuperCallStmtAST::codegen(CodeGenerator& generator) {
    return generator.visit(*this);
}
