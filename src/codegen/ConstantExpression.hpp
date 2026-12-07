#pragma once

#include <llvm/ADT/APInt.h>
#include <string>

class ExprAST;

// An exact rational number: numerator / denominator in lowest terms, with a
// positive denominator. Both are signed integers of kConstantBits bits, which
// behave like unbounded integers for every value that fits.
constexpr unsigned kConstantBits = 256;

struct Rational {
    llvm::APInt numerator = llvm::APInt(kConstantBits, 0);
    llvm::APInt denominator = llvm::APInt(kConstantBits, 1);

    bool isInteger() const { return denominator.isOne(); }
    std::string toString() const;
};

struct ConstantValue {
    Rational value;
    // A decimal literal (`1.5`) makes the whole expression a float constant
    // by default, and keeps it from converting to an integer type.
    bool hasDecimalLiteral = false;
};

// The result of evaluating an expression made only of literals and
// operators (a constant expression, see operators.md, "Numeric literals").
struct ConstantResult {
    enum State {
        NotConstant, // the expression has a variable, call, bool or char in it
        Value,       // `value` holds its exact value
        Error,       // a constant expression that has no value: `error` says why
    };
    State state = NotConstant;
    ConstantValue value;
    std::string error;
};

ConstantResult evaluateConstantExpression(const ExprAST& expr);
