#pragma once

#include "commonAST.hpp"
#include <string>
#include <memory>
#include <vector>
#include <cstdint>
#include <llvm/IR/Value.h>

class CodeGenerator;

class ExprAST {
    public:
        virtual ~ExprAST() = default;
		virtual llvm::Value *codegen(CodeGenerator& generator) = 0;
};

// An integer literal. It has no type of its own: see ConstantExpression.hpp.
class IntegerExprAST : public ExprAST {
    public:
        IntegerExprAST(uint64_t value) : value(value) {}
        uint64_t getValue() const { return value; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        uint64_t value;
};

// A decimal literal, kept as written (`3.25`) so its value is exact.
class FloatExprAST : public ExprAST {
    public:
        FloatExprAST(const std::string& text) : text(text) {}
        const std::string& getText() const { return text; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::string text;
};

class BoolExprAST : public ExprAST {
    public:
        BoolExprAST(bool value) : value(value) {}
        bool getValue() const { return value; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        bool value;
};

// A char literal: one Unicode scalar value.
class CharExprAST : public ExprAST {
    public:
        CharExprAST(uint32_t value) : value(value) {}
        uint32_t getValue() const { return value; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        uint32_t value;
};

class StrExprAST : public ExprAST {
    public:
        StrExprAST(const std::string& value) : value(value) {}
        const std::string& getValue() const { return value; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::string value;
};

class ArrayLiteralExprAST : public ExprAST {
    public:
        ArrayLiteralExprAST(std::vector<std::unique_ptr<ExprAST>> elements)
            : elements(std::move(elements)) {}
        const std::vector<std::unique_ptr<ExprAST>>& getElements() const { return elements; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::vector<std::unique_ptr<ExprAST>> elements;
};

// `new T[n]`, or the fill form `new T[n](value)`. `fill` is null without one.
class ArrayNewExprAST : public ExprAST {
    public:
        ArrayNewExprAST(std::unique_ptr<TypeAST> elementType, std::unique_ptr<ExprAST> size, std::unique_ptr<ExprAST> fill)
            : elementType(std::move(elementType)), size(std::move(size)), fill(std::move(fill)) {}
        const TypeAST* getElementType() const { return elementType.get(); }
        ExprAST* getSize() const { return size.get(); }
        ExprAST* getFill() const { return fill.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::unique_ptr<TypeAST> elementType;
        std::unique_ptr<ExprAST> size;
        std::unique_ptr<ExprAST> fill;
};

// `this`: the object an instance method, constructor or instance field
// initializer runs on.
class ThisExprAST : public ExprAST {
    public:
        llvm::Value *codegen(CodeGenerator& generator) override;
};

// `super` in `super.method(args)`: the current object, with the method looked
// up from the superclass and called without dispatch. Only a call's receiver.
class SuperExprAST : public ExprAST {
    public:
        llvm::Value *codegen(CodeGenerator& generator) override;
};

// `new ClassName(args)`: a new object, set up by the class's constructor.
class NewExprAST : public ExprAST {
    public:
        NewExprAST(const std::string& className, std::vector<std::unique_ptr<ExprAST>> args)
            : className(className), args(std::move(args)) {}
        const std::string& getClassName() const { return className; }
        const std::vector<std::unique_ptr<ExprAST>>& getArgs() const { return args; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::string className;
        std::vector<std::unique_ptr<ExprAST>> args;
};

// `e.member`: `length` of an array or str (its number of elements or
// characters), `ClassName.field` for a static field, or `object.field` for a
// field of an object.
class MemberExprAST : public ExprAST {
    public:
        MemberExprAST(std::unique_ptr<ExprAST> operand, const std::string& member)
            : operand(std::move(operand)), member(member) {}
        ExprAST* getOperand() const { return operand.get(); }
        std::unique_ptr<ExprAST> takeOperand() { return std::move(operand); }
        const std::string& getMember() const { return member; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::unique_ptr<ExprAST> operand;
        std::string member;
};

// `null`: no value, for a nullable type (`T?`).
class NullExprAST : public ExprAST {
    public:
        llvm::Value *codegen(CodeGenerator& generator) override;
};

// The operand of `?.` inside its member access: `a?.b` is the access `_.b`
// on the value of `a`, which the code generator binds to `_` once it knows
// that value isn't null. See SafeNavExprAST.
class PlaceholderExprAST : public ExprAST {
    public:
        llvm::Value *codegen(CodeGenerator& generator) override;
};

// `operand?.member` or `operand?.method(args)`: null if `operand` is null,
// and otherwise the member access `access` (a MemberExprAST or CallExprAST)
// on its value, through `placeholder`.
class SafeNavExprAST : public ExprAST {
    public:
        SafeNavExprAST(std::unique_ptr<ExprAST> operand, std::unique_ptr<ExprAST> access, const PlaceholderExprAST* placeholder)
            : operand(std::move(operand)), access(std::move(access)), placeholder(placeholder) {}
        ExprAST* getOperand() const { return operand.get(); }
        ExprAST* getAccess() const { return access.get(); }
        const PlaceholderExprAST* getPlaceholder() const { return placeholder; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::unique_ptr<ExprAST> operand;
        std::unique_ptr<ExprAST> access;
        const PlaceholderExprAST* placeholder;
};

// `lhs ?? rhs`: the value of `lhs`, or `rhs` (only evaluated then) if it is
// null.
class CoalesceExprAST : public ExprAST {
    public:
        CoalesceExprAST(std::unique_ptr<ExprAST> lhs, std::unique_ptr<ExprAST> rhs) : lhs(std::move(lhs)), rhs(std::move(rhs)) {}
        ExprAST* getLHS() const { return lhs.get(); }
        ExprAST* getRHS() const { return rhs.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::unique_ptr<ExprAST> lhs;
        std::unique_ptr<ExprAST> rhs;
};

// `operand instanceof ClassName`, whether the object is one of the class
// (false for null), and `operand as ClassName`: the object if it is one,
// and otherwise null.
class TypeTestExprAST : public ExprAST {
    public:
        enum Kind { INSTANCEOF, AS };
        TypeTestExprAST(Kind kind, std::unique_ptr<ExprAST> operand, const std::string& className)
            : kind(kind), operand(std::move(operand)), className(className) {}
        Kind getKind() const { return kind; }
        ExprAST* getOperand() const { return operand.get(); }
        const std::string& getClassName() const { return className; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        Kind kind;
        std::unique_ptr<ExprAST> operand;
        std::string className;
};

// `e[index]`: an element of an array, or a character of a str.
class IndexExprAST : public ExprAST {
    public:
        IndexExprAST(std::unique_ptr<ExprAST> operand, std::unique_ptr<ExprAST> index)
            : operand(std::move(operand)), index(std::move(index)) {}
        ExprAST* getOperand() const { return operand.get(); }
        ExprAST* getIndex() const { return index.get(); }
        std::unique_ptr<ExprAST> takeOperand() { return std::move(operand); }
        std::unique_ptr<ExprAST> takeIndex() { return std::move(index); }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::unique_ptr<ExprAST> operand;
        std::unique_ptr<ExprAST> index;
};

class IdentifierExprAST : public ExprAST {
    public:
        IdentifierExprAST(const std::string &name) : name(name) {}
        const std::string &getName() const { return name; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::string name;
};

// `name(args)`: a call of a method of the current class (on the current
// object, unless the method is static), or `receiver.name(args)`: a call of a
// method of the object `receiver`, or of a static method when the receiver
// names a class. `receiver` is null without one.
class CallExprAST : public ExprAST {
    public:
        CallExprAST(std::unique_ptr<ExprAST> receiver, const std::string &name, std::vector<std::unique_ptr<ExprAST>> args)
            : receiver(std::move(receiver)), name(name), args(std::move(args)) {}
        ExprAST *getReceiver() const { return receiver.get(); }
        const std::string &getName() const { return name; }
        const std::vector<std::unique_ptr<ExprAST>> &getArgs() const { return args; }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::unique_ptr<ExprAST> receiver;
        std::string name;
        std::vector<std::unique_ptr<ExprAST>> args;
};

// `(T) operand`: an explicit, checked conversion.
class CastExprAST : public ExprAST {
    public:
        CastExprAST(std::unique_ptr<TypeAST> type, std::unique_ptr<ExprAST> operand)
            : type(std::move(type)), operand(std::move(operand)) {}
        const TypeAST* getType() const { return type.get(); }
        ExprAST* getOperand() const { return operand.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;
    private:
        std::unique_ptr<TypeAST> type;
        std::unique_ptr<ExprAST> operand;
};

class BinaryExprAST : public ExprAST {
    public:

		enum Operator {
			PLUS,
			MINUS,
			MULTIPLY,
			DIVIDE,
			MODULO,
			EQUAL,
			NOT_EQUAL,
			LESS_THAN,
			LESS_EQUAL,
			GREATER_THAN,
			GREATER_EQUAL,
			LOGICAL_AND,
			LOGICAL_OR,
			BIT_AND,
			BIT_OR,
			BIT_XOR,
			SHIFT_LEFT,
			SHIFT_RIGHT,
		};


        BinaryExprAST(int op, std::unique_ptr<ExprAST> lhs, std::unique_ptr<ExprAST> rhs)
            : op(op), lhs(std::move(lhs)), rhs(std::move(rhs)) {}
        
        int getOp() const { return op; }
        ExprAST *getLHS() const { return lhs.get(); }
        ExprAST *getRHS() const { return rhs.get(); }
        llvm::Value *codegen(CodeGenerator& generator) override;
        
    private:
        int op;
        std::unique_ptr<ExprAST> lhs;
        std::unique_ptr<ExprAST> rhs;
};

class UnaryExprAST : public ExprAST {
	public:
		enum Operator {
			NEGATE,
			LOGICAL_NOT,
			BIT_NOT,
		};

		UnaryExprAST(int op, std::unique_ptr<ExprAST> operand)
			: op(op), operand(std::move(operand)) {}
		
		int getOp() const { return op; }
		ExprAST *getOperand() const { return operand.get(); }
		llvm::Value *codegen(CodeGenerator& generator) override;
		
	private:
		int op;
		std::unique_ptr<ExprAST> operand;
};

