#include <algorithm>
#include <functional>

#include "parser.hpp"
#include "../lexer/tokens.hpp"
#include "../codegen/CodeGenerator.hpp"

bool Parser::parse(CodeGenerator& generator) {

	Parser::logln("======== Starting Lexing  ========");

	// Start parsing by getting the first token
	lexer.getNextToken();
	std::vector<std::unique_ptr<ClassAST>> classes;

	int16_t currentToken = lexer.getCurrentToken();
	while (currentToken != tok_eof) {
		switch (currentToken) {
			case tok_integer_literal:
				parseIntegerValue();
				Parser::logln("Parsed Integer Value");
				break;
			case tok_float_literal:
				parseFloatValue();
				Parser::logln("Parsed Float Value");
				break;
			case tok_true:
			case tok_false:
				parseBoolValue();
				Parser::logln("Parsed Bool Value");
				break;
			case tok_char_literal:
				parseCharValue();
				Parser::logln("Parsed Char Value");
				break;
			case tok_identifier:
				parseIdentifier();
				Parser::logln("Parsed Identifier");
				break;
			case tok_abstract:
			case tok_final:
			case tok_class:
				{
					const Lexer::Position start = lexer.mark();
					auto classAST = parseClassDefinition();
					if (!classAST) {
						std::cerr << "Error: Failed to parse class definition." << std::endl;
						return false;
					}
					if (!classAST->getTypeParameters().empty()) {
						// Only its instances are compiled: see instantiateGenericClasses.
						const std::string& name = classAST->getName();
						if (!genericClasses.emplace(name, GenericClass{classAST->getTypeParameters(), start}).second) {
							std::cerr << "Error: Generic class '" << name << "' is declared twice." << std::endl;
							return false;
						}
						break;
					}
					classes.push_back(std::move(classAST));
				}
				break;
			default:
				perror("Unknown token encountered during parsing.");
				return false;
		}

		currentToken = lexer.getNextToken();
	}

	Parser::logln("======== Parsing completed ========.");
	if (classes.empty()) {
		std::cerr << "Error: No compilable class/program was found in source." << std::endl;
		return false;
	}

	if (!instantiateGenericClasses(classes)) {
		return false;
	}

	// Instances of generic methods are made while code is generated, once a
	// call tells their type arguments.
	generator.setMethodInstantiator([this](const MethodImplAST& method, const std::vector<std::unique_ptr<TypeAST>>& typeArguments,
	                                       const std::string& instanceName, std::vector<std::unique_ptr<ClassAST>>& newClasses) {
		return instantiateMethod(method, typeArguments, instanceName, newClasses);
	});

	// Code is generated only once every class is parsed, so classes can refer
	// to classes declared after them.
	if (!generator.codegenProgram(classes)) {
		std::cerr << "Error: Failed to generate LLVM IR for class." << std::endl;
		return false;
	}

	if (verbose) {
		generator.dumpIR();
	}
	return true;
}

// Parses each generic class again for every set of type arguments it is used
// with, adding the instances to `classes`. An instance can use more of them.
// The first call gets every class parsed; later ones, made while generating
// code for an instance of a generic method, only get the new instances.
bool Parser::instantiateGenericClasses(std::vector<std::unique_ptr<ClassAST>>& classes) {
	if (classNames.empty()) {
		classNames.insert("Object");
		for (const auto& classAST : classes) {
			if (genericClasses.count(classAST->getName())) {
				std::cerr << "Error: Class '" << classAST->getName() << "' is declared twice, once as a generic class." << std::endl;
				return false;
			}
			classNames.insert(classAST->getName());
		}
	}

	// Every class in a type argument exists; an instance in one is checked as
	// an instance of its own.
	std::function<bool(const TypeAST&, const std::string&)> checkTypeArgument = [&](const TypeAST& type, const std::string& instance) {
		if (const auto* nullable = dynamic_cast<const NullableTypeAST*>(&type)) {
			return checkTypeArgument(*nullable->getInner(), instance);
		}
		if (const auto* array = dynamic_cast<const ArrayTypeAST*>(&type)) {
			return checkTypeArgument(*array->getElementType(), instance);
		}
		const auto* classType = dynamic_cast<const ClassTypeAST*>(&type);
		if (!classType || classNames.count(classType->getName()) || genericInstanceNames.count(classType->getName())) {
			return true;
		}
		std::cerr << "Error: Unknown class '" << classType->getName() << "' in the type arguments of '" << instance << "'." << std::endl;
		return false;
	};

	// A generic class that uses itself with ever larger type arguments, as
	// `class A<T> { A<A<T>> next; }` does, would never stop.
	const size_t maxNesting = 16;
	// Parsing an instance can add instances, but leaves the earlier ones in place.
	for (; nextGenericInstance < genericInstances.size(); ++nextGenericInstance) {
		const GenericInstance& instance = genericInstances[nextGenericInstance];
		size_t depth = 0;
		size_t maxDepth = 0;
		for (char c : instance.name) {
			depth += c == '<';
			depth -= c == '>';
			maxDepth = std::max(maxDepth, depth);
		}
		if (maxDepth > maxNesting) {
			std::cerr << "Error: The type arguments of '" << instance.name << "' nest more than " << maxNesting
			          << " deep; does a generic class use itself with ever larger type arguments?" << std::endl;
			return false;
		}

		const auto generic = genericClasses.find(instance.genericName);
		if (generic == genericClasses.end()) {
			if (classNames.count(instance.genericName)) {
				std::cerr << "Error: Class '" << instance.genericName << "' isn't generic, so '" << instance.name
				          << "' can't give it type arguments." << std::endl;
			} else {
				std::cerr << "Error: Unknown class '" << instance.genericName << "' in '" << instance.name << "'." << std::endl;
			}
			return false;
		}
		const size_t expected = generic->second.typeParameters.size();
		if (instance.typeArguments().size() != expected) {
			std::cerr << "Error: Class '" << instance.genericName << "' takes " << expected << " type argument" << (expected == 1 ? "" : "s")
			          << ", but '" << instance.name << "' gives " << instance.typeArguments().size() << "." << std::endl;
			return false;
		}
		for (const auto& argument : instance.typeArguments()) {
			if (!checkTypeArgument(*argument, instance.name)) {
				return false;
			}
		}

		lexer.reset(generic->second.start);
		instantiating = &instance;
		auto classAST = parseClassDefinition();
		instantiating = nullptr;
		if (!classAST) {
			std::cerr << "Error: Failed to parse '" << instance.name << "'." << std::endl;
			return false;
		}
		classAST->setInstanceType(std::unique_ptr<ClassTypeAST>(static_cast<ClassTypeAST*>(cloneType(*instance.type).release())));
		classes.push_back(std::move(classAST));
	}

	for (const std::string& name : plainClassNames) {
		if (const auto generic = genericClasses.find(name); generic != genericClasses.end()) {
			std::string parameters;
			for (const std::string& parameter : generic->second.typeParameters) {
				parameters += (parameters.empty() ? "" : ", ") + parameter;
			}
			std::cerr << "Error: Class '" << name << "' is generic, so it needs type arguments, as in '" << name << "<" << parameters
			          << ">'." << std::endl;
			return false;
		}
	}
	return true;
}

// Parses generic method `method` again with its type parameters standing for
// `typeArguments`, for the instance `instanceName` ("C.max<i32>"). The
// instances of generic classes it uses for the first time are added to
// `newClasses`. Null on an error.
std::unique_ptr<MethodImplAST> Parser::instantiateMethod(const MethodImplAST& method, const std::vector<std::unique_ptr<TypeAST>>& typeArguments,
                                                         const std::string& instanceName,
                                                         std::vector<std::unique_ptr<ClassAST>>& newClasses) {
	const MethodTemplate& methodTemplate = methodTemplates.at(&method);
	this->typeArguments.clear();
	for (const auto& [parameter, argument] : methodTemplate.classTypeArguments) {
		this->typeArguments[parameter] = cloneType(*argument);
	}
	for (size_t i = 0; i < typeArguments.size(); ++i) {
		this->typeArguments[method.getTypeParameters()[i]] = cloneType(*typeArguments[i]);
	}
	recordInstances = true;
	instantiatingMethod = true;
	lexer.reset(methodTemplate.start);
	std::vector<std::unique_ptr<FieldDeclAST>> fields;
	std::vector<std::unique_ptr<MethodImplAST>> methodImpls;
	std::vector<std::unique_ptr<MethodImplAST>> constructors;
	std::unique_ptr<MethodImplAST> destructor;
	const bool parsed = parseClassMember(methodTemplate.className, fields, methodImpls, constructors, destructor);
	instantiatingMethod = false;
	this->typeArguments.clear();
	if (!parsed || methodImpls.size() != 1 || !instantiateGenericClasses(newClasses)) {
		std::cerr << "Error: Failed to parse '" << instanceName << "'." << std::endl;
		return nullptr;
	}
	return std::move(methodImpls[0]);
}
