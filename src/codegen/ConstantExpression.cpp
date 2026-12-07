#include "ConstantExpression.hpp"

#include <llvm/ADT/APInt.h>
#include <llvm/ADT/SmallString.h>

#include "../ast/exprAST.hpp"

namespace {

using llvm::APInt;

ConstantResult makeError(const std::string& message) {
    ConstantResult result;
    result.state = ConstantResult::Error;
    result.error = message;
    return result;
}

ConstantResult makeValue(const Rational& value, bool hasDecimalLiteral) {
    ConstantResult result;
    result.state = ConstantResult::Value;
    result.value.value = value;
    result.value.hasDecimalLiteral = hasDecimalLiteral;
    return result;
}

const char* const kTooLarge = "Constant expression is too large";

// numerator / denominator in lowest terms with a positive denominator.
// `denominator` must not be zero.
Rational normalize(APInt numerator, APInt denominator) {
    if (denominator.isNegative()) {
        numerator.negate();
        denominator.negate();
    }
    const APInt divisor = llvm::APIntOps::GreatestCommonDivisor(numerator.abs(), denominator);
    Rational result;
    result.numerator = numerator.sdiv(divisor);
    result.denominator = denominator.sdiv(divisor);
    return result;
}

// The exact value of a decimal literal such as `3.25` (325 / 100).
bool parseDecimal(const std::string& text, Rational& out) {
    APInt numerator(kConstantBits, 0);
    APInt denominator(kConstantBits, 1);
    const APInt ten(kConstantBits, 10);
    bool afterPoint = false;
    bool overflow = false;
    for (char c : text) {
        if (c == '.') {
            afterPoint = true;
            continue;
        }
        numerator = numerator.smul_ov(ten, overflow);
        if (overflow) {
            return false;
        }
        numerator = numerator.sadd_ov(APInt(kConstantBits, c - '0'), overflow);
        if (afterPoint) {
            denominator = denominator.smul_ov(ten, overflow);
        }
        if (overflow) {
            return false;
        }
    }
    out = normalize(numerator, denominator);
    return true;
}

ConstantResult evaluateBinary(int op, const ConstantValue& left, const ConstantValue& right) {
    const bool hasDecimal = left.hasDecimalLiteral || right.hasDecimalLiteral;
    const Rational& l = left.value;
    const Rational& r = right.value;
    bool overflow = false;
    bool step = false;
    auto mul = [&](const APInt& a, const APInt& b) {
        APInt result = a.smul_ov(b, step);
        overflow |= step;
        return result;
    };

    switch (op) {
        case BinaryExprAST::PLUS:
        case BinaryExprAST::MINUS: {
            const APInt a = mul(l.numerator, r.denominator);
            const APInt b = mul(r.numerator, l.denominator);
            const APInt numerator = op == BinaryExprAST::PLUS ? a.sadd_ov(b, step) : a.ssub_ov(b, step);
            overflow |= step;
            const APInt denominator = mul(l.denominator, r.denominator);
            if (overflow) {
                return makeError(kTooLarge);
            }
            return makeValue(normalize(numerator, denominator), hasDecimal);
        }
        case BinaryExprAST::MULTIPLY: {
            const APInt numerator = mul(l.numerator, r.numerator);
            const APInt denominator = mul(l.denominator, r.denominator);
            if (overflow) {
                return makeError(kTooLarge);
            }
            return makeValue(normalize(numerator, denominator), hasDecimal);
        }
        case BinaryExprAST::DIVIDE: {
            if (r.numerator.isZero()) {
                return makeError("Division by zero in a constant expression");
            }
            const APInt numerator = mul(l.numerator, r.denominator);
            const APInt denominator = mul(l.denominator, r.numerator);
            if (overflow) {
                return makeError(kTooLarge);
            }
            return makeValue(normalize(numerator, denominator), hasDecimal);
        }
        default:
            break;
    }

    // Comparisons and logical operators aren't folded: their operands are
    // constants on their own.
    switch (op) {
        case BinaryExprAST::MODULO:
        case BinaryExprAST::BIT_AND:
        case BinaryExprAST::BIT_OR:
        case BinaryExprAST::BIT_XOR:
        case BinaryExprAST::SHIFT_LEFT:
        case BinaryExprAST::SHIFT_RIGHT:
            break;
        default:
            return ConstantResult();
    }

    // The remaining operators only take integers.
    if (!l.isInteger() || !r.isInteger()) {
        return makeError("Operator needs integer constants, but " + (l.isInteger() ? r : l).toString() + " is not an integer");
    }
    Rational result;
    switch (op) {
        case BinaryExprAST::MODULO:
            if (r.numerator.isZero()) {
                return makeError("Modulo by zero in a constant expression");
            }
            result.numerator = l.numerator.srem(r.numerator); // the sign of the dividend
            break;
        case BinaryExprAST::BIT_AND:
            result.numerator = l.numerator & r.numerator;
            break;
        case BinaryExprAST::BIT_OR:
            result.numerator = l.numerator | r.numerator;
            break;
        case BinaryExprAST::BIT_XOR:
            result.numerator = l.numerator ^ r.numerator;
            break;
        case BinaryExprAST::SHIFT_LEFT:
        case BinaryExprAST::SHIFT_RIGHT: {
            // A constant has no bit width yet: the converted result is checked
            // against its type instead. Amounts are kept below 64.
            if (r.numerator.isNegative() || r.numerator.uge(64)) {
                return makeError("Shift amount " + r.toString() + " out of range in a constant expression (must be 0 to 63)");
            }
            const unsigned amount = static_cast<unsigned>(r.numerator.getZExtValue());
            if (op == BinaryExprAST::SHIFT_RIGHT) {
                result.numerator = l.numerator.ashr(amount); // rounds toward negative infinity
            } else {
                result.numerator = l.numerator.sshl_ov(amount, overflow);
                if (overflow) {
                    return makeError(kTooLarge);
                }
            }
            break;
        }
        default:
            return ConstantResult();
    }
    return makeValue(result, hasDecimal);
}

}

std::string Rational::toString() const {
    llvm::SmallString<40> text;
    numerator.toString(text, 10, true);
    if (!isInteger()) {
        text += "/";
        denominator.toString(text, 10, true);
    }
    return std::string(text);
}

ConstantResult evaluateConstantExpression(const ExprAST& expr) {
    if (const auto* integer = dynamic_cast<const IntegerExprAST*>(&expr)) {
        Rational value;
        value.numerator = APInt(kConstantBits, integer->getValue());
        return makeValue(value, false);
    }

    if (const auto* decimal = dynamic_cast<const FloatExprAST*>(&expr)) {
        Rational value;
        if (!parseDecimal(decimal->getText(), value)) {
            return makeError("Decimal literal " + decimal->getText() + " has too many digits");
        }
        return makeValue(value, true);
    }

    if (const auto* unary = dynamic_cast<const UnaryExprAST*>(&expr)) {
        if (unary->getOp() != UnaryExprAST::NEGATE && unary->getOp() != UnaryExprAST::BIT_NOT) {
            return ConstantResult();
        }
        ConstantResult operand = evaluateConstantExpression(*unary->getOperand());
        if (operand.state != ConstantResult::Value) {
            return operand;
        }
        Rational value = operand.value.value;
        if (unary->getOp() == UnaryExprAST::NEGATE) {
            value.numerator.negate();
        } else {
            if (!value.isInteger()) {
                return makeError("Operator ~ needs an integer constant, but " + value.toString() + " is not an integer");
            }
            value.numerator.flipAllBits(); // ~x == -x - 1
        }
        return makeValue(value, operand.value.hasDecimalLiteral);
    }

    if (const auto* binary = dynamic_cast<const BinaryExprAST*>(&expr)) {
        ConstantResult left = evaluateConstantExpression(*binary->getLHS());
        if (left.state != ConstantResult::Value) {
            return left;
        }
        ConstantResult right = evaluateConstantExpression(*binary->getRHS());
        if (right.state != ConstantResult::Value) {
            return right;
        }
        return evaluateBinary(binary->getOp(), left.value, right.value);
    }

    return ConstantResult();
}
