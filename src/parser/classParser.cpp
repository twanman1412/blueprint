#include <algorithm>
#include <iostream>
#include <memory>

#include "parser.hpp"
#include "../lexer/tokens.hpp"

// [abstract | final] class Name [<T, U>] [: Superclass, Application] { <fields, methods, constructors and a destructor> }
// Parsing an instance of a generic class (see instantiateGenericClasses)
// gives a class named after the instance, with its type parameters replaced.
std::unique_ptr<ClassAST> Parser::parseClassDefinition() {
	Parser::logln("Parsing Class Definition...");

	bool isAbstract = false;
	bool isFinal = false;
	while (lexer.getCurrentToken() == tok_abstract || lexer.getCurrentToken() == tok_final) {
		bool& seen = lexer.getCurrentToken() == tok_abstract ? isAbstract : isFinal;
		if (seen) {
			std::cerr << "Error: Repeated class modifier." << std::endl;
			return nullptr;
		}
		seen = true;
		lexer.getNextToken();
	}
	if (isAbstract && isFinal) {
		std::cerr << "Error: A class can't be both abstract, which only its subclasses can be created of, and final, which can't have any." << std::endl;
		return nullptr;
	}
	if (lexer.getCurrentToken() != tok_class) {
		std::cerr << "Error: Expected 'class' keyword." << std::endl;
		return nullptr;
	}

	if (lexer.getNextToken() != tok_identifier) {
		std::cerr << "Error: Expected class name identifier." << std::endl;
		return nullptr;
	}
	const std::string className = lexer.getIdentifierName();

	std::vector<std::string> typeParameters;
	int16_t currentToken = lexer.getNextToken();
	if (currentToken == '<') {
		if (!parseTypeParameters("class '" + className + "'", className, typeParameters)) {
			return nullptr;
		}
		currentToken = lexer.getCurrentToken();
	}
	// While the class is parsed, each type parameter stands for its type
	// argument in an instance, and for itself when the generic class is
	// first checked.
	typeArguments.clear();
	for (size_t i = 0; i < typeParameters.size(); ++i) {
		typeArguments[typeParameters[i]] = instantiating ? cloneType(*instantiating->typeArguments()[i])
		                                                 : std::make_unique<ClassTypeAST>(typeParameters[i]);
	}
	recordInstances = typeParameters.empty() || instantiating;
	struct GenericScope {
		Parser& parser;
		~GenericScope() {
			parser.typeArguments.clear();
			parser.recordInstances = true;
		}
	} genericScope{*this};

	// The ':' list. The code generator checks what its names are.
	std::vector<std::string> supertypeNames;
	if (currentToken == ':') {
		do {
			if (lexer.getNextToken() != tok_identifier) {
				std::cerr << "Error: Expected a class or blueprint name in the ':' list of class '" << className << "'." << std::endl;
				return nullptr;
			}
			const std::string name = lexer.getIdentifierName();
			if (typeArguments.count(name)) {
				std::cerr << "Error: Class '" << className << "' can't extend its type parameter '" << name << "'." << std::endl;
				return nullptr;
			}
			if (name == "Application" && !typeParameters.empty()) {
				std::cerr << "Error: Generic class '" << className << "' can't list Application; the class that does can't be generic."
				          << std::endl;
				return nullptr;
			}
			lexer.getNextToken();
			auto supertype = parseClassTypeRest(name);
			if (!supertype) {
				return nullptr;
			}
			supertypeNames.push_back(spellType(*supertype));
			currentToken = lexer.getCurrentToken();
		} while (currentToken == ',');
	}

	if (currentToken != '{') {
		std::cerr << "Error: Expected '{' after the header of class '" << className << "'." << std::endl;
		return nullptr;
	}
	lexer.getNextToken();

	std::vector<std::unique_ptr<FieldDeclAST>> fields;
	std::vector<std::unique_ptr<MethodImplAST>> methodImpls;
	std::vector<std::unique_ptr<MethodImplAST>> constructors;
	std::unique_ptr<MethodImplAST> destructor;
	while (lexer.getCurrentToken() != '}') {
		if (lexer.getCurrentToken() == tok_eof) {
			std::cerr << "Error: Unterminated body of class '" << className << "'." << std::endl;
			return nullptr;
		}
		if (!parseClassMember(className, fields, methodImpls, constructors, destructor)) {
			return nullptr;
		}
	}

	// The current token stays on the closing '}': the top-level loop moves past it.
	if (instantiating) {
		return std::make_unique<ClassAST>(instantiating->name, std::move(fields), std::move(methodImpls), std::move(constructors),
		                                  std::move(supertypeNames), isAbstract, isFinal, std::move(destructor));
	}
	return std::make_unique<ClassAST>(className, std::move(fields), std::move(methodImpls), std::move(constructors),
	                                  std::move(supertypeNames), isAbstract, isFinal, std::move(destructor), std::move(typeParameters));
}

// The type parameters `<T, U>` of `owner` ("class 'Box'", "method 'max'"),
// starting at the '<'. None may be named `reserved`. Moves past the '>'.
bool Parser::parseTypeParameters(const std::string& owner, const std::string& reserved, std::vector<std::string>& typeParameters) {
	do {
		if (lexer.getNextToken() != tok_identifier) {
			std::cerr << "Error: Expected a type parameter name in the header of " << owner << "." << std::endl;
			return false;
		}
		const std::string name = lexer.getIdentifierName();
		if (name == reserved || std::find(typeParameters.begin(), typeParameters.end(), name) != typeParameters.end()) {
			std::cerr << "Error: The type parameters of " << owner << " can't include '" << name << "'; "
			          << (name == reserved ? "it is the name of the " + owner.substr(0, owner.find(' ')) + "." : "it is there already.")
			          << std::endl;
			return false;
		}
		typeParameters.push_back(name);
	} while (lexer.getNextToken() == ',');
	if (lexer.getCurrentToken() != '>') {
		std::cerr << "Error: Expected ',' or '>' after type parameter '" << typeParameters.back() << "' of " << owner << "." << std::endl;
		return false;
	}
	lexer.getNextToken();
	return true;
}

// The type parameters of the member at the current token if it is a generic
// method, `T max<T>(...)`, found by reading ahead to its '('; none otherwise.
// They are needed before the return type, which may use them. Stays at the
// current token.
std::vector<std::string> Parser::scanMethodTypeParameters() {
	const Lexer::Position start = lexer.mark();
	std::vector<std::pair<int16_t, std::string>> tokens;
	int16_t token = lexer.getCurrentToken();
	while (token != '(' && token != ';' && token != '=' && token != '{' && token != '}' && token != tok_eof) {
		tokens.emplace_back(token, token == tok_identifier ? lexer.getIdentifierName() : "");
		token = lexer.getNextToken();
	}
	lexer.reset(start);

	// `name < T , U > (`: identifiers and commas back to the '<'.
	std::vector<std::string> parameters;
	if (token != '(' || tokens.empty() || tokens.back().first != '>') {
		return parameters;
	}
	size_t i = tokens.size() - 1;
	while (i-- > 0 && tokens[i].first != '<') {
		if (tokens[i].first == tok_identifier) {
			parameters.insert(parameters.begin(), tokens[i].second);
		} else if (tokens[i].first != ',') {
			return {};
		}
	}
	if (i == 0 || i == static_cast<size_t>(-1) || tokens[i - 1].first != tok_identifier) {
		return {};
	}
	return parameters;
}

// One member: `[public] [static] T name(params) { body }`, a field
// declaration `[public] [static] T a [= value], b [= value];`, a
// constructor `[public] ClassName(params) { body }`, or the destructor
// `[public] ~ClassName() { body }`. Moves past the member.
bool Parser::parseClassMember(const std::string& className,
                              std::vector<std::unique_ptr<FieldDeclAST>>& fields,
                              std::vector<std::unique_ptr<MethodImplAST>>& methodImpls,
                              std::vector<std::unique_ptr<MethodImplAST>>& constructors,
                              std::unique_ptr<MethodImplAST>& destructor) {
	// A generic method is checked with its type parameters standing for
	// themselves, and no instances are recorded; the code generator asks for
	// its instances (see instantiateMethod), when its type parameters stand
	// for their type arguments already.
	const Lexer::Position start = lexer.mark();
	const std::vector<std::string> methodTypeParameters = instantiatingMethod ? std::vector<std::string>{} : scanMethodTypeParameters();
	const bool recordTemplate = recordInstances;
	for (const std::string& parameter : methodTypeParameters) {
		if (typeArguments.count(parameter)) {
			std::cerr << "Error: A method of class '" << className << "' can't have a type parameter '" << parameter
			          << "'; the class has one with that name." << std::endl;
			return false;
		}
	}
	for (const std::string& parameter : methodTypeParameters) {
		typeArguments[parameter] = std::make_unique<ClassTypeAST>(parameter); // parseTypeParameters reports a repeated one
	}
	if (!methodTypeParameters.empty()) {
		recordInstances = false;
	}
	struct MethodScope {
		Parser& parser;
		const std::vector<std::string>& parameters;
		bool recordInstances;
		~MethodScope() {
			for (const std::string& parameter : parameters) {
				parser.typeArguments.erase(parameter);
			}
			parser.recordInstances = recordInstances;
		}
	} methodScope{*this, methodTypeParameters, recordTemplate};

	// Modifiers, in any order: at most one access modifier, `static` and `final`.
	bool hasAccessModifier = false;
	Access access = Access::Private;
	bool isStatic = false;
	bool isFinal = false;
	while (TokenUtils::isAccessModifierToken(lexer.getCurrentToken()) || lexer.getCurrentToken() == tok_static
	       || lexer.getCurrentToken() == tok_final) {
		const int16_t modifier = lexer.getCurrentToken();
		bool& seen = modifier == tok_static ? isStatic : modifier == tok_final ? isFinal : hasAccessModifier;
		if (seen) {
			std::cerr << (modifier == tok_static  ? "Error: Repeated 'static' in a member declaration."
			              : modifier == tok_final ? "Error: Repeated 'final' in a member declaration."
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

	if (lexer.getCurrentToken() == '~') {
		if (isStatic || isFinal) {
			std::cerr << "Error: The destructor of class '" << className << "' can't be " << (isStatic ? "static" : "final")
			          << "." << std::endl;
			return false;
		}
		if (destructor) {
			std::cerr << "Error: Class '" << className << "' declares two destructors; a class has at most one." << std::endl;
			return false;
		}
		destructor = parseDestructor(access, className);
		return destructor != nullptr;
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
			type = parseClassTypeRest(name);
			if (!type) {
				return false;
			}
			if (lexer.getCurrentToken() == '?') {
				type = ParserUtils::makeNullable(std::move(type));
				lexer.getNextToken();
			}
		} else {
			if (name != className) {
				std::cerr << "Error: Method '" << name << "' needs a return type; only the constructor, named after class '"
				          << className << "', has none." << std::endl;
				return false;
			}
			if (isStatic || isFinal) {
				std::cerr << "Error: The constructor of class '" << className << "' can't be " << (isStatic ? "static" : "final")
				          << "." << std::endl;
				return false;
			}
			auto constructor = parseConstructorRest(access, className);
			if (!constructor) {
				return false;
			}
			constructors.push_back(std::move(constructor));
			return true;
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

	// `T max<T>(...)`: an instance has no type parameters of its own.
	std::vector<std::string> typeParameters;
	if (lexer.getNextToken() == '<') {
		if (!parseTypeParameters("method '" + name + "'", "", typeParameters)) {
			return false;
		}
		if (lexer.getCurrentToken() != '(') {
			std::cerr << "Error: Expected '(' after the type parameters of method '" << name << "'." << std::endl;
			return false;
		}
		if (instantiatingMethod) {
			typeParameters.clear();
		}
	}
	if (lexer.getCurrentToken() == '(') {
		auto method = parseMethodRest(access, isStatic, isFinal, std::move(type), name, typeParameters);
		if (!method) {
			return false;
		}
		Parser::logln("Parsed Method Implementation");
		if (!typeParameters.empty() && recordTemplate) {
			MethodTemplate& methodTemplate = methodTemplates[method.get()];
			methodTemplate.start = start;
			methodTemplate.className = className;
			methodTemplate.classTypeArguments.clear();
			for (const auto& [parameter, argument] : typeArguments) {
				if (std::find(typeParameters.begin(), typeParameters.end(), parameter) == typeParameters.end()) {
					methodTemplate.classTypeArguments[parameter] = cloneType(*argument);
				}
			}
		}
		methodImpls.push_back(std::move(method));
		return true;
	}

	if (isFinal) {
		std::cerr << "Error: Field '" << name << "' is final; final fields aren't supported yet." << std::endl;
		return false;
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
		// Each declarator gets its own copy of the type.
		fields.push_back(std::make_unique<FieldDeclAST>(access, isStatic, cloneType(*type), name, std::move(initializer)));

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
std::unique_ptr<MethodImplAST> Parser::parseMethodRest(Access access, bool isStatic, bool isFinal, std::unique_ptr<TypeAST> returnType,
                                                       const std::string& methodName, std::vector<std::string> typeParameters) {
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
		isStatic,
		isFinal,
		std::move(typeParameters)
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

// Parses the destructor `~ClassName() { body }`, starting at the '~'. Moves
// past the '}'. The destructor is a void method without parameters named
// `~ClassName`.
std::unique_ptr<MethodImplAST> Parser::parseDestructor(Access access, const std::string& className) {
	Parser::logln("Parsing Destructor...");

	if (lexer.getNextToken() != tok_identifier || lexer.getIdentifierName() != className) {
		std::cerr << "Error: The destructor of class '" << className << "' must be named '~" << className << "'." << std::endl;
		return nullptr;
	}
	if (lexer.getNextToken() != '(') {
		std::cerr << "Error: Expected '()' after '~" << className << "'." << std::endl;
		return nullptr;
	}
	const std::string owner = "the destructor of class '" + className + "'";
	std::vector<std::unique_ptr<TypedIdentifierAST>> params;
	if (!parseParameters(owner, params)) {
		return nullptr;
	}
	if (!params.empty()) {
		std::cerr << "Error: The destructor of class '" << className << "' can't have parameters." << std::endl;
		return nullptr;
	}
	std::vector<std::unique_ptr<StmtAST>> body;
	if (!parseBlockBody(owner, body)) {
		return nullptr;
	}

	return std::make_unique<MethodImplAST>(
		access,
		std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::VOID),
		"~" + className,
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
