#include <iostream>
#include <memory>
#include <cstdint>

#include "parser.hpp"
#include "../lexer/tokens.hpp"

std::unique_ptr<ExprAST> Parser::parsePrimaryExpression() {
	int16_t currentToken = lexer.getCurrentToken();
	switch (currentToken) {
		case '(':
			return parseParenExpression();
		case tok_integer_literal:
			return parseIntegerValue();
		case tok_float_literal:
			return parseFloatValue();
		case tok_true:
		case tok_false:
			return parseBoolValue();
		case tok_char_literal:
			return parseCharValue();
		case tok_identifier:
			{
				std::string name = lexer.getIdentifierName();
				lexer.getNextToken();
				return parseIdentifierRest(name);
			}
		case tok_this:
			lexer.getNextToken();
			return std::make_unique<ThisExprAST>();
		case tok_null:
			lexer.getNextToken();
			return std::make_unique<NullExprAST>();
		case tok_super:
			if (lexer.getNextToken() == '(') {
				std::cerr << "Error: super(...) can only be the first statement of a constructor." << std::endl;
				return nullptr;
			}
			return parseSuperRest();
		case tok_str_literal:
			return parseStrValue();
		case tok_new:
			return parseNew();
		case '{':
			return parseArrayLiteral();
		default:
			std::cerr << "Error: Unknown primary expression token." << std::endl;
			std::cerr << "Token: " << currentToken << std::endl;
			return nullptr;
	}
}

// What follows an identifier `name` that starts an expression, with the
// current token after it: a call `name(args)`, or else the name itself (an
// element `name[index]` is a postfix expression).
std::unique_ptr<ExprAST> Parser::parseIdentifierRest(const std::string& name) {
	if (lexer.getCurrentToken() == '(') {
		return parseCallRest(nullptr, name);
	}
	return std::make_unique<IdentifierExprAST>(name);
}

// The rest of `super.method(args)`, starting at the '.' after `super`.
std::unique_ptr<ExprAST> Parser::parseSuperRest() {
	if (lexer.getCurrentToken() != '.' || lexer.getNextToken() != tok_identifier) {
		std::cerr << "Error: Expected '.method(...)' after 'super'." << std::endl;
		return nullptr;
	}
	const std::string method = lexer.getIdentifierName();
	if (lexer.getNextToken() != '(') {
		std::cerr << "Error: Expected '(' after 'super." << method << "': super only calls methods of the superclass." << std::endl;
		return nullptr;
	}
	return parseCallRest(std::make_unique<SuperExprAST>(), method);
}

std::unique_ptr<IntegerExprAST> Parser::parseIntegerValue() {
	uint64_t value = lexer.getIntegerValue();
    lexer.getNextToken();
    return std::make_unique<IntegerExprAST>(value);
}

std::unique_ptr<FloatExprAST> Parser::parseFloatValue() {
    std::string text = lexer.getFloatText();
    lexer.getNextToken();
    return std::make_unique<FloatExprAST>(text);
}

std::unique_ptr<BoolExprAST> Parser::parseBoolValue() {
	bool value = lexer.getCurrentToken() == tok_true;
    lexer.getNextToken();
    return std::make_unique<BoolExprAST>(value);
}

std::unique_ptr<CharExprAST> Parser::parseCharValue() {
    uint32_t value = lexer.getCharValue();
    lexer.getNextToken();
    return std::make_unique<CharExprAST>(value);
}

std::unique_ptr<StrExprAST> Parser::parseStrValue() {
    std::string value = lexer.getStringValue();
    lexer.getNextToken();
    return std::make_unique<StrExprAST>(value);
}

std::unique_ptr<IdentifierExprAST> Parser::parseIdentifier() {
    std::string name = lexer.getIdentifierName();
    lexer.getNextToken();
    return std::make_unique<IdentifierExprAST>(name);
}

std::unique_ptr<ArrayLiteralExprAST> Parser::parseArrayLiteral() {
	lexer.getNextToken(); // consume '{'
	std::vector<std::unique_ptr<ExprAST>> elements;
	while (lexer.getCurrentToken() != '}') {
		auto elem = parseExpression();
		if (!elem) return nullptr;
		elements.push_back(std::move(elem));
		if (lexer.getCurrentToken() == ',') {
			lexer.getNextToken();
		} else if (lexer.getCurrentToken() != '}') {
			std::cerr << "Error: Expected ',' or '}' in array literal." << std::endl;
			return nullptr;
		}
	}
	lexer.getNextToken(); // consume '}'
	return std::make_unique<ArrayLiteralExprAST>(std::move(elements));
}

// `new ClassName(args)`, or an array `new T[n]` / `new T[n](value)`, starting
// at `new`.
std::unique_ptr<ExprAST> Parser::parseNew() {
	if (lexer.getNextToken() != tok_identifier) {
		auto elementType = ParserUtils::getPrimitiveTypeFromToken(lexer.getCurrentToken());
		if (!elementType) {
			std::cerr << "Error: Expected a type after 'new'." << std::endl;
			return nullptr;
		}
		lexer.getNextToken();
		return parseArrayNewRest(std::move(elementType));
	}
	const std::string name = lexer.getIdentifierName();
	lexer.getNextToken();
	auto type = parseClassTypeRest(name);
	if (!type) {
		return nullptr;
	}
	// `new T[n]`, `new T?[n]`: an array, of a type parameter too.
	if (lexer.getCurrentToken() == '[' || lexer.getCurrentToken() == '?') {
		return parseArrayNewRest(std::move(type));
	}
	if (typeArguments.count(name)) {
		std::cerr << "Error: Can't create an object of type parameter '" << name << "', which may stand for any type." << std::endl;
		return nullptr;
	}
	const std::string className = spellType(*type);
	if (lexer.getCurrentToken() != '(') {
		std::cerr << "Error: Expected '(' or '[' after 'new " << className << "'." << std::endl;
		return nullptr;
	}
	std::vector<std::unique_ptr<ExprAST>> args;
	if (!parseArguments(className, args)) {
		return nullptr;
	}
	return std::make_unique<NewExprAST>(className, std::move(args));
}

// The rest of `new T[n]` or `new T[n](value)`, after `new` and the type
// `elementType`: at the '?' of `new T?[n]`, or at the '['.
std::unique_ptr<ArrayNewExprAST> Parser::parseArrayNewRest(std::unique_ptr<TypeAST> elementType) {
	const auto* primitive = dynamic_cast<const PrimitiveTypeAST*>(elementType.get());
	if (primitive && primitive->getKind() == PrimitiveTypeAST::VOID) {
		std::cerr << "Error: void has no values, so there are no arrays of it." << std::endl;
		return nullptr;
	}
	if (lexer.getCurrentToken() == '?') {
		elementType = ParserUtils::makeNullable(std::move(elementType));
		lexer.getNextToken();
	}
	if (lexer.getCurrentToken() != '[') {
		std::cerr << "Error: Expected '[' after the element type in a new array." << std::endl;
		return nullptr;
	}
	lexer.getNextToken(); // move past '['
	auto sizeExpr = parseExpression();
	if (!sizeExpr) return nullptr;
	if (lexer.getCurrentToken() != ']') {
		std::cerr << "Error: Expected ']' after array size." << std::endl;
		return nullptr;
	}
	if (lexer.getNextToken() == '[') {
		std::cerr << "Error: 'new T[n][m]' isn't supported yet: make an array of arrays, and fill it with new arrays one by one." << std::endl;
		return nullptr;
	}

	// The fill form: new T[n](value).
	std::unique_ptr<ExprAST> fillExpr;
	if (lexer.getCurrentToken() == '(') {
		lexer.getNextToken();
		fillExpr = parseExpression();
		if (!fillExpr) return nullptr;
		if (lexer.getCurrentToken() != ')') {
			std::cerr << "Error: Expected ')' after the fill value of a new array." << std::endl;
			return nullptr;
		}
		lexer.getNextToken();
	}
	return std::make_unique<ArrayNewExprAST>(std::move(elementType), std::move(sizeExpr), std::move(fillExpr));
}
