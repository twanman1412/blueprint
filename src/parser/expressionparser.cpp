#include <iostream>
#include <map>

#include "parser.hpp"
#include "../lexer/tokens.hpp"

namespace {

enum class Associativity { Left, Right, None };

// The `op` of the operators that don't make a BinaryExprAST.
constexpr int kCoalesce = -1;   // `??`: a CoalesceExprAST
constexpr int kAs = -2;         // `as`: a TypeTestExprAST
constexpr int kInstanceOf = -3; // `instanceof`: a TypeTestExprAST

struct BinaryOperatorInfo {
    int op;      // BinaryExprAST::Operator
    int level;   // level in the precedence table; lower binds tighter
    Associativity associativity;
};

// Binary operators by their level in the precedence table of syntax.md.
// Missing levels belong to operators that don't exist yet (`==>` / `<==>` at
// 16) or that are only loop syntax so far (`..` at 10). `??`, `as` and
// `instanceof` don't make a BinaryExprAST; the right operand of `as` and
// `instanceof` is a class name.
// "None" operators can't be chained: `a < b < c` is a compile error.
const std::map<int16_t, BinaryOperatorInfo>& getBinaryOperators() {
    static const std::map<int16_t, BinaryOperatorInfo> operators = {
        {'*', {BinaryExprAST::MULTIPLY, 4, Associativity::Left}},
        {'/', {BinaryExprAST::DIVIDE, 4, Associativity::Left}},
        {'%', {BinaryExprAST::MODULO, 4, Associativity::Left}},
        {'+', {BinaryExprAST::PLUS, 5, Associativity::Left}},
        {'-', {BinaryExprAST::MINUS, 5, Associativity::Left}},
        {tok_shift_left, {BinaryExprAST::SHIFT_LEFT, 6, Associativity::Left}},
        {tok_shift_right, {BinaryExprAST::SHIFT_RIGHT, 6, Associativity::Left}},
        {'&', {BinaryExprAST::BIT_AND, 7, Associativity::Left}},
        {'^', {BinaryExprAST::BIT_XOR, 8, Associativity::Left}},
        {'|', {BinaryExprAST::BIT_OR, 9, Associativity::Left}},
        {tok_coalesce, {kCoalesce, 11, Associativity::Right}},
        {tok_as, {kAs, 3, Associativity::Left}},
        {tok_instanceof, {kInstanceOf, 12, Associativity::None}},
        {'<', {BinaryExprAST::LESS_THAN, 12, Associativity::None}},
        {tok_less_equal, {BinaryExprAST::LESS_EQUAL, 12, Associativity::None}},
        {'>', {BinaryExprAST::GREATER_THAN, 12, Associativity::None}},
        {tok_greater_equal, {BinaryExprAST::GREATER_EQUAL, 12, Associativity::None}},
        {tok_equal_equal, {BinaryExprAST::EQUAL, 13, Associativity::None}},
        {tok_not_equal, {BinaryExprAST::NOT_EQUAL, 13, Associativity::None}},
        {tok_and_and, {BinaryExprAST::LOGICAL_AND, 14, Associativity::Left}},
        {tok_or_or, {BinaryExprAST::LOGICAL_OR, 15, Associativity::Left}},
    };
    return operators;
}

const BinaryOperatorInfo* findBinaryOperator(int16_t token) {
    const auto& operators = getBinaryOperators();
    auto it = operators.find(token);
    return it == operators.end() ? nullptr : &it->second;
}

constexpr int kRangeLevel = 10;
constexpr int kLoosestBinaryLevel = 15;

}

std::unique_ptr<ExprAST> Parser::parseExpression() {
    Parser::logln("Parsing Expression...");
    auto lhs = parseUnaryExpression();
    if (!lhs) {
        return nullptr;
    }
    auto expr = parseBinaryOpRHS(kLoosestBinaryLevel, std::move(lhs));
    if (expr && lexer.getCurrentToken() == '=') {
        // Nothing can follow an expression with `=`: `x = y = 0` and `if (x = 5)`.
        std::cerr << "Error: Assignment is a statement, not an expression (use '==' to compare)." << std::endl;
        return nullptr;
    }
    return expr;
}

// One bound of `a..b` / `a..=b`: only operators that bind tighter than `..`,
// so `0..n + 1` works and `0..n < m` doesn't parse.
std::unique_ptr<ExprAST> Parser::parseRangeBound() {
    auto lhs = parseUnaryExpression();
    if (!lhs) {
        return nullptr;
    }
    return parseBinaryOpRHS(kRangeLevel - 1, std::move(lhs));
}

std::unique_ptr<ExprAST> Parser::parseBinaryExpression() {
    return parseExpression();
}

std::unique_ptr<ExprAST> Parser::parseUnaryExpression() {
    const int16_t currentToken = lexer.getCurrentToken();
    int unaryOperator = -1;
    if (currentToken == '-') {
        unaryOperator = UnaryExprAST::NEGATE;
    } else if (currentToken == '!') {
        unaryOperator = UnaryExprAST::LOGICAL_NOT;
    } else if (currentToken == '~') {
        unaryOperator = UnaryExprAST::BIT_NOT;
    }

    if (unaryOperator >= 0) {
        lexer.getNextToken();
        auto operand = parseUnaryExpression();
        if (!operand) {
            return nullptr;
        }
        return std::make_unique<UnaryExprAST>(unaryOperator, std::move(operand));
    }

    return parsePostfixExpression(parsePrimaryExpression());
}

// Member access after a primary expression: `e.member`, a call
// `e.method(args)`, or a destructor call `e.~Name()`, a call of the method
// `~Name`; and `e?.member` and `e?.method(args)`. The code generator decides
// what a member means.
std::unique_ptr<ExprAST> Parser::parsePostfixExpression(std::unique_ptr<ExprAST> expr) {
    while (expr && (lexer.getCurrentToken() == '.' || lexer.getCurrentToken() == tok_safe_dot || lexer.getCurrentToken() == '[')) {
        // `e[index]`, as in `this.items[i]` and `grid[i][j]`.
        if (lexer.getCurrentToken() == '[') {
            lexer.getNextToken();
            auto index = parseExpression();
            if (!index) {
                return nullptr;
            }
            if (lexer.getCurrentToken() != ']') {
                std::cerr << "Error: Expected ']' after an index." << std::endl;
                return nullptr;
            }
            lexer.getNextToken();
            expr = std::make_unique<IndexExprAST>(std::move(expr), std::move(index));
            continue;
        }
        if (lexer.getCurrentToken() == tok_safe_dot) {
            if (lexer.getNextToken() != tok_identifier) {
                std::cerr << "Error: Expected a member name after '?.'." << std::endl;
                return nullptr;
            }
            const std::string member = lexer.getIdentifierName();
            auto placeholder = std::make_unique<PlaceholderExprAST>();
            const PlaceholderExprAST* bound = placeholder.get();
            std::unique_ptr<ExprAST> access;
            if (lexer.getNextToken() == '(') {
                access = parseCallRest(std::move(placeholder), member);
            } else {
                access = std::make_unique<MemberExprAST>(std::move(placeholder), member);
            }
            if (!access) {
                return nullptr;
            }
            expr = std::make_unique<SafeNavExprAST>(std::move(expr), std::move(access), bound);
            continue;
        }
        if (lexer.getNextToken() == '~') {
            if (lexer.getNextToken() != tok_identifier) {
                std::cerr << "Error: Expected a class name after '.~'." << std::endl;
                return nullptr;
            }
            const std::string destructor = "~" + lexer.getIdentifierName();
            if (lexer.getNextToken() != '(' || lexer.getNextToken() != ')') {
                std::cerr << "Error: Expected '()' after '" << destructor << "': a destructor takes no arguments." << std::endl;
                return nullptr;
            }
            lexer.getNextToken();
            expr = std::make_unique<CallExprAST>(std::move(expr), destructor, std::vector<std::unique_ptr<ExprAST>>{});
            continue;
        }
        if (lexer.getCurrentToken() != tok_identifier) {
            std::cerr << "Error: Expected a member name after '.'." << std::endl;
            return nullptr;
        }
        const std::string member = lexer.getIdentifierName();

        if (lexer.getNextToken() == '(') {
            expr = parseCallRest(std::move(expr), member);
            continue;
        }
        expr = std::make_unique<MemberExprAST>(std::move(expr), member);
    }
    return expr;
}

std::unique_ptr<ExprAST> Parser::parseParenExpression() {
    Parser::logln("Parsing Parenthesized Expression...");

    if (lexer.getCurrentToken() != '(') {
        std::cerr << "Error: Expected '(' at the start of parenthesized expression." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();

    // `(T) x`: no expression starts with a type name, so the type decides it.
    // The operand is a prefix expression, so `(i8) a + b` is `((i8) a) + b`.
    if (TokenUtils::isPrimitiveTypeToken(lexer.getCurrentToken()) && lexer.getCurrentToken() != tok_void) {
        auto type = ParserUtils::getPrimitiveTypeFromToken(lexer.getCurrentToken());
        if (lexer.getNextToken() != ')') {
            std::cerr << "Error: Expected ')' after the type of a cast." << std::endl;
            return nullptr;
        }
        lexer.getNextToken();
        auto operand = parseUnaryExpression();
        if (!operand) {
            return nullptr;
        }
        return std::make_unique<CastExprAST>(std::move(type), std::move(operand));
    }

    std::unique_ptr<ExprAST> expr = parseExpression();
    if (!expr) {
        return nullptr;
    }

    if (lexer.getCurrentToken() != ')') {
        std::cerr << "Error: Expected ')' at the end of parenthesized expression." << std::endl;
        return nullptr;
    }

    // `(ClassName) x`: a name in parentheses followed by the start of an
    // operand, which can't follow a parenthesized expression. With a binary
    // operator after it, as in `(a) - b`, it is an expression.
    const int16_t next = lexer.getNextToken();
    const bool operandFollows = next == tok_identifier || next == tok_this || next == tok_new || next == tok_super
        || next == tok_null || next == '(' || next == '!' || next == '~' || next == tok_integer_literal
        || next == tok_float_literal || next == tok_char_literal || next == tok_str_literal || next == tok_true
        || next == tok_false;
    if (const auto* name = dynamic_cast<const IdentifierExprAST*>(expr.get()); name && operandFollows) {
        auto operand = parseUnaryExpression();
        if (!operand) {
            return nullptr;
        }
        // In a generic class, `(T) x` casts to the type T stands for.
        auto type = parseClassTypeRest(name->getName());
        if (!type) {
            return nullptr;
        }
        if (dynamic_cast<const NullableTypeAST*>(type.get())) {
            std::cerr << "Error: Can't cast to '" << spellType(*type) << "', a nullable type; use 'as'." << std::endl;
            return nullptr;
        }
        return std::make_unique<CastExprAST>(std::move(type), std::move(operand));
    }
    return expr;
}

// Precedence climbing: extends `lhs` with operators at `maxLevel` or tighter.
std::unique_ptr<ExprAST> Parser::parseBinaryOpRHS(int maxLevel, std::unique_ptr<ExprAST> lhs) {
    // Level of the non-associative operator `lhs` ends with, to reject chains.
    int chainedLevel = -1;
    while (true) {
        const BinaryOperatorInfo* info = findBinaryOperator(lexer.getCurrentToken());
        if (!info || info->level > maxLevel) {
            return lhs;
        }

        if (info->associativity == Associativity::None && info->level == chainedLevel) {
            std::cerr << "Error: Comparison operators can't be chained (like 'a < b < c'); use parentheses or '&&'." << std::endl;
            return nullptr;
        }

        if (info->op == kAs || info->op == kInstanceOf) {
            const char* name = info->op == kAs ? "as" : "instanceof";
            if (lexer.getNextToken() != tok_identifier) {
                std::cerr << "Error: Expected a class name after '" << name << "'; so far only classes can be tested." << std::endl;
                return nullptr;
            }
            const std::string className = lexer.getIdentifierName();
            lexer.getNextToken();
            auto type = parseClassTypeRest(className);
            if (!type) {
                return nullptr;
            }
            if (dynamic_cast<const NullableTypeAST*>(type.get())) {
                std::cerr << "Error: '" << name << "' can't test for '" << spellType(*type) << "', a nullable type." << std::endl;
                return nullptr;
            }
            lhs = std::make_unique<TypeTestExprAST>(info->op == kAs ? TypeTestExprAST::AS : TypeTestExprAST::INSTANCEOF,
                                                    std::move(lhs), spellType(*type));
            chainedLevel = info->associativity == Associativity::None ? info->level : -1;
            continue;
        }

        lexer.getNextToken();
        auto rhs = parseUnaryExpression();
        if (!rhs) {
            return nullptr;
        }

        // A left-associative right operand only takes tighter operators; a
        // right-associative one also takes operators of the same level.
        const int rhsMaxLevel = info->associativity == Associativity::Right ? info->level : info->level - 1;
        rhs = parseBinaryOpRHS(rhsMaxLevel, std::move(rhs));
        if (!rhs) {
            return nullptr;
        }

        if (info->op == kCoalesce) {
            lhs = std::make_unique<CoalesceExprAST>(std::move(lhs), std::move(rhs));
        } else {
            lhs = std::make_unique<BinaryExprAST>(info->op, std::move(lhs), std::move(rhs));
        }
        chainedLevel = info->associativity == Associativity::None ? info->level : -1;
    }
}
