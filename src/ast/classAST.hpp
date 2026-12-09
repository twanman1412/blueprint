#pragma once

#include <string>
#include <vector>
#include <memory>

#include "programAST.hpp"
#include "stmtAST.hpp"
#include "commonAST.hpp"
#include "exprAST.hpp"

class CodeGenerator;

class AccessModifierAST {
	public: 
		enum AccessModifierKind {
			PUBLIC,
		};

		AccessModifierAST(AccessModifierKind kind) : kind(kind) {}
		AccessModifierKind getKind() const { return kind; }

	private:
		AccessModifierKind kind;
};

// One declarator of a field declaration: `i32 a = 1, b;` gives two fields.
// `initializer` is null without one.
class FieldDeclAST {
	public:
		FieldDeclAST(bool isStatic, std::unique_ptr<TypeAST> type, const std::string &name, std::unique_ptr<ExprAST> initializer)
			: isStatic(isStatic), type(std::move(type)), name(name), initializer(std::move(initializer)) {}

		bool getIsStatic() const { return isStatic; }
		const TypeAST *getType() const { return type.get(); }
		const std::string &getName() const { return name; }
		ExprAST *getInitializer() const { return initializer.get(); }

	private:
		bool isStatic;
		std::unique_ptr<TypeAST> type;
		std::string name;
		std::unique_ptr<ExprAST> initializer;
};

class MethodImplAST {
	public:
		MethodImplAST() = default;
		MethodImplAST(
				std::vector<std::unique_ptr<AccessModifierAST>> accessModifiers,
				std::unique_ptr<TypeAST> returnType, 
				const std::string &name, 
				std::vector<std::unique_ptr<TypedIdentifierAST>> params, 
				std::vector<std::unique_ptr<StmtAST>> body,
				bool isStatic = false)
				: accessModifiers(std::move(accessModifiers)), returnType(std::move(returnType)), name(name), params(std::move(params)), body(std::move(body)), isStatic(isStatic) {}

		const std::vector<std::unique_ptr<AccessModifierAST>> &getAccessModifiers() const { return accessModifiers; }
		bool getIsStatic() const { return isStatic; }
		const TypeAST *getReturnType() const { return returnType.get(); }
		const std::string &getName() const { return name; }
		const std::vector<std::unique_ptr<TypedIdentifierAST>> &getParams() const { return params; }
		const std::vector<std::unique_ptr<StmtAST>> &getBody() const { return body; }
		llvm::Value *codegen(CodeGenerator& generator);

	private:
		std::vector<std::unique_ptr<AccessModifierAST>> accessModifiers;
		std::unique_ptr<TypeAST> returnType;
		std::string name;
		std::vector<std::unique_ptr<TypedIdentifierAST>> params;
		std::vector<std::unique_ptr<StmtAST>> body;
		bool isStatic = false;
};

// A class. Its constructor is a void method named after the class; without
// one (null), the class has an implicit constructor without parameters.
class ClassAST : public ProgramAST {
	public:
		ClassAST(const std::string &name,
				std::vector<std::unique_ptr<FieldDeclAST>> fields,
				std::vector<std::unique_ptr<MethodImplAST>> methodImpls,
				std::unique_ptr<MethodImplAST> constructor,
				std::vector<std::string> blueprintNames = {})
			: name(name), fields(std::move(fields)), methodImpls(std::move(methodImpls)), constructor(std::move(constructor)),
			  blueprintNames(std::move(blueprintNames)) {}

		const std::string &getName() const { return name; }
		const std::vector<std::unique_ptr<FieldDeclAST>> &getFields() const { return fields; }
		const std::vector<std::unique_ptr<MethodImplAST>> &getMethodImpls() const { return methodImpls; }
		MethodImplAST *getConstructor() const { return constructor.get(); }
		const std::vector<std::string> &getBlueprintNames() const { return blueprintNames; }
		llvm::Value *codegen(CodeGenerator& generator) override;

	private:
		std::string name;
		std::vector<std::unique_ptr<FieldDeclAST>> fields;
		std::vector<std::unique_ptr<MethodImplAST>> methodImpls;
		std::unique_ptr<MethodImplAST> constructor;
		std::vector<std::string> blueprintNames;
};

