#include <iostream>
#include <memory>

#include "parser.hpp"
#include "../lexer/tokens.hpp"

// class Name [: Application] { <fields, methods and a constructor> }
std::unique_ptr<ClassAST> Parser::parseClassDefinition() {
	Parser::logln("Parsing Class Definition...");

	if (lexer.getCurrentToken() != tok_class) {
		std::cerr << "Error: Expected 'class' keyword." << std::endl;
		return nullptr;
	}

	if (lexer.getNextToken() != tok_identifier) {
		std::cerr << "Error: Expected class name identifier." << std::endl;
		return nullptr;
	}
	const std::string className = lexer.getIdentifierName();

	// The ':' list. Application is the only name it can hold until
	// inheritance and blueprints exist.
	std::vector<std::string> blueprintNames;
	int16_t currentToken = lexer.getNextToken();
	if (currentToken == ':') {
		do {
			if (lexer.getNextToken() != tok_identifier) {
				std::cerr << "Error: Expected a class or blueprint name in the ':' list of class '" << className << "'." << std::endl;
				return nullptr;
			}
			const std::string name = lexer.getIdentifierName();
			if (name != "Application") {
				std::cerr << "Error: Unknown class or blueprint '" << name << "' in the ':' list of class '" << className
				          << "'; only Application exists so far." << std::endl;
				return nullptr;
			}
			blueprintNames.push_back(name);
			currentToken = lexer.getNextToken();
		} while (currentToken == ',');
	}

	if (currentToken != '{') {
		std::cerr << "Error: Expected '{' after the header of class '" << className << "'." << std::endl;
		return nullptr;
	}
	lexer.getNextToken();

	std::vector<std::unique_ptr<FieldDeclAST>> fields;
	std::vector<std::unique_ptr<MethodImplAST>> methodImpls;
	std::unique_ptr<MethodImplAST> constructor;
	while (lexer.getCurrentToken() != '}') {
		if (lexer.getCurrentToken() == tok_eof) {
			std::cerr << "Error: Unterminated body of class '" << className << "'." << std::endl;
			return nullptr;
		}
		if (!parseClassMember(className, fields, methodImpls, constructor)) {
			return nullptr;
		}
	}

	// The current token stays on the closing '}': the top-level loop moves past it.
	return std::make_unique<ClassAST>(className, std::move(fields), std::move(methodImpls), std::move(constructor),
	                                  std::move(blueprintNames));
}

// One member: `[public] [static] T name(params) { body }`, a field
// declaration `[public] [static] T a [= value], b [= value];`, or the
// constructor `[public] ClassName(params) { body }`. Moves past the member.
bool Parser::parseClassMember(const std::string& className,
                              std::vector<std::unique_ptr<FieldDeclAST>>& fields,
                              std::vector<std::unique_ptr<MethodImplAST>>& methodImpls,
                              std::unique_ptr<MethodImplAST>& constructor) {
	// Modifiers, in any order: at most one access modifier, and `static`.
	bool hasAccessModifier = false;
	Access access = Access::Private;
	bool isStatic = false;
	while (TokenUtils::isAccessModifierToken(lexer.getCurrentToken()) || lexer.getCurrentToken() == tok_static) {
		const int16_t modifier = lexer.getCurrentToken();
		bool& seen = modifier == tok_static ? isStatic : hasAccessModifier;
		if (seen) {
			std::cerr << (modifier == tok_static ? "Error: Repeated 'static' in a member declaration."
			                                     : "Error: A member can have only one access modifier.") << std::endl;
			return false;
		}
		seen = true;
		if (modifier == tok_public) {
			access = Access::Public;
		} else if (modifier == tok_protected) {
			access = Access::Protected;
		}
		lexer.getNextToken();
	}

	// A member that starts with a name is the constructor `Name(...)`, or a
	// field or method of the class type `Name`.
	std::unique_ptr<TypeAST> type;
	if (lexer.getCurrentToken() == tok_identifier) {
		const std::string name = lexer.getIdentifierName();
		if (lexer.getNextToken() != '(') {
			if (lexer.getCurrentToken() == '[') {
				std::cerr << "Error: Arrays of objects aren't supported yet." << std::endl;
				return false;
			}
			type = std::make_unique<ClassTypeAST>(name);
		} else {
			if (name != className) {
				std::cerr << "Error: Method '" << name << "' needs a return type; only the constructor, named after class '"
				          << className << "', has none." << std::endl;
				return false;
			}
			if (isStatic) {
				std::cerr << "Error: The constructor of class '" << className << "' can't be static." << std::endl;
				return false;
			}
			if (constructor) {
				std::cerr << "Error: Class '" << className << "' has two constructors; overloading isn't supported yet." << std::endl;
				return false;
			}
			constructor = parseConstructorRest(access, className);
			return constructor != nullptr;
		}
	}

	if (!type) {
		if (!TokenUtils::isPrimitiveTypeToken(lexer.getCurrentToken())) {
			std::cerr << "Error: Expected a field, method or constructor declaration." << std::endl;
			return false;
		}
		type = parseVariableType();
		if (!type) {
			return false;
		}
	}

	if (lexer.getCurrentToken() != tok_identifier) {
		std::cerr << "Error: Expected a field or method name." << std::endl;
		return false;
	}
	const std::string name = lexer.getIdentifierName();

	if (lexer.getNextToken() == '(') {
		auto method = parseMethodRest(access, isStatic, std::move(type), name);
		if (!method) {
			return false;
		}
		Parser::logln("Parsed Method Implementation");
		methodImpls.push_back(std::move(method));
		return true;
	}

	return parseFieldDeclaratorsRest(access, isStatic, std::move(type), name, fields);
}

// Parses the rest of a field declaration after `T name`, up to and including
// the ';': an optional initializer, then more `, name [= value]` declarators.
bool Parser::parseFieldDeclaratorsRest(Access access, bool isStatic, std::unique_ptr<TypeAST> type, const std::string& firstName,
                                       std::vector<std::unique_ptr<FieldDeclAST>>& fields) {
	if (dynamic_cast<const ArrayTypeAST*>(type.get())) {
		std::cerr << "Error: Field '" << firstName << "' has an array type; array fields aren't supported yet." << std::endl;
		return false;
	}
	const auto* primitiveType = dynamic_cast<const PrimitiveTypeAST*>(type.get());
	if (primitiveType && primitiveType->getKind() == PrimitiveTypeAST::VOID) {
		std::cerr << "Error: Field '" << firstName << "' can't have type void." << std::endl;
		return false;
	}
	// Each declarator gets its own copy of the type.
	auto copyType = [&]() -> std::unique_ptr<TypeAST> {
		if (primitiveType) {
			return std::make_unique<PrimitiveTypeAST>(primitiveType->getKind());
		}
		return std::make_unique<ClassTypeAST>(static_cast<const ClassTypeAST&>(*type).getName());
	};

	std::string name = firstName;
	while (true) {
		std::unique_ptr<ExprAST> initializer;
		if (lexer.getCurrentToken() == '=') {
			lexer.getNextToken();
			initializer = parseExpression();
			if (!initializer) {
				return false;
			}
		}
		fields.push_back(std::make_unique<FieldDeclAST>(access, isStatic, copyType(), name, std::move(initializer)));

		if (lexer.getCurrentToken() == ';') {
			lexer.getNextToken();
			return true;
		}
		if (lexer.getCurrentToken() != ',') {
			std::cerr << "Error: Expected ',', '=' or ';' after field '" << name << "'." << std::endl;
			return false;
		}
		if (lexer.getNextToken() != tok_identifier) {
			std::cerr << "Error: Expected a field name after ','." << std::endl;
			return false;
		}
		name = lexer.getIdentifierName();
		lexer.getNextToken();
	}
}

// Parses the rest of a method after `T name`, from the '(' of its parameter
// list to the '}' that closes its body. Moves past the '}'.
std::unique_ptr<MethodImplAST> Parser::parseMethodRest(Access access, bool isStatic, std::unique_ptr<TypeAST> returnType, const std::string& methodName) {
	Parser::logln("Parsing Method Implementation...");

	if (dynamic_cast<const ArrayTypeAST*>(returnType.get())) {
		std::cerr << "Error: Method '" << methodName << "' returns an array; arrays can't be returned yet." << std::endl;
		return nullptr;
	}

	const std::string owner = "method '" + methodName + "'";
	std::vector<std::unique_ptr<TypedIdentifierAST>> params;
	std::vector<std::unique_ptr<StmtAST>> body;
	if (!parseParameters(owner, params) || !parseBlockBody(owner, body)) {
		return nullptr;
	}

	return std::make_unique<MethodImplAST>(
		access,
		std::move(returnType),
		methodName,
		std::move(params),
		std::move(body),
		isStatic
	);
}

// Parses the rest of a constructor after `ClassName`, from the '(' of its
// parameter list to the '}' that closes its body. Moves past the '}'. The
// constructor is a void method named after its class.
std::unique_ptr<MethodImplAST> Parser::parseConstructorRest(Access access, const std::string& className) {
	Parser::logln("Parsing Constructor...");

	const std::string owner = "the constructor of class '" + className + "'";
	std::vector<std::unique_ptr<TypedIdentifierAST>> params;
	std::vector<std::unique_ptr<StmtAST>> body;
	if (!parseParameters(owner, params) || !parseBlockBody(owner, body)) {
		return nullptr;
	}

	return std::make_unique<MethodImplAST>(
		access,
		std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::VOID),
		className,
		std::move(params),
		std::move(body)
	);
}

// Parses a parameter list `(T a, U b)`, starting at the '('. Moves past the
// ')'. `owner` names what the parameters belong to in error messages.
bool Parser::parseParameters(const std::string& owner, std::vector<std::unique_ptr<TypedIdentifierAST>>& params) {
	int16_t currentToken = lexer.getNextToken(); // move past '('
	while (currentToken != ')') {
		if ((!TokenUtils::isPrimitiveTypeToken(currentToken) || currentToken == tok_void) && currentToken != tok_identifier) {
			std::cerr << "Error: Expected a parameter type in " << owner << "." << std::endl;
			return false;
		}
		// An array parameter is only valid for main(str[] args): the code
		// generator checks it.
		auto paramType = parseVariableType();
		if (!paramType) {
			return false;
		}

		if (lexer.getCurrentToken() != tok_identifier) {
			std::cerr << "Error: Expected a parameter name in " << owner << "." << std::endl;
			return false;
		}
		params.push_back(ParserUtils::makeTypedIdentifier(std::move(paramType), lexer.getIdentifierName()));

		currentToken = lexer.getNextToken();
		if (currentToken == ',') {
			currentToken = lexer.getNextToken();
		} else if (currentToken != ')') {
			std::cerr << "Error: Expected ',' or ')' after parameter." << std::endl;
			return false;
		}
	}
	lexer.getNextToken(); // move past ')'
	return true;
}

// Parses a body `{ statements }`, starting at the '{'. Moves past the '}'.
// `owner` names what the body belongs to in error messages.
bool Parser::parseBlockBody(const std::string& owner, std::vector<std::unique_ptr<StmtAST>>& body) {
	if (lexer.getCurrentToken() != '{') {
		std::cerr << "Error: Expected '{' to start the body of " << owner << "." << std::endl;
		return false;
	}

	int16_t currentToken = lexer.getNextToken();
	while (currentToken != '}') {
		if (currentToken == tok_eof) {
			std::cerr << "Error: Unterminated body of " << owner << "." << std::endl;
			return false;
		}
		std::unique_ptr<StmtAST> stmt = parseStatement();
		if (!stmt) {
			return false;
		}
		body.push_back(std::move(stmt));
		currentToken = lexer.getCurrentToken();
	}
	lexer.getNextToken(); // move past '}'
	return true;
}
