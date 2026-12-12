#pragma once

#include <string>
#include <vector>
#include <memory>

#include "programAST.hpp"
#include "stmtAST.hpp"
#include "commonAST.hpp"
#include "exprAST.hpp"

class CodeGenerator;

// Where a member can be used from: private members only in their own class,
// protected ones also in its subclasses, public ones everywhere. A member without an access modifier is private.
enum class Access {
	Private,
	Protected,
	Public,
};

// One declarator of a field declaration: `i32 a = 1, b;` gives two fields.
// `initializer` is null without one.
class FieldDeclAST {
	public:
		FieldDeclAST(Access access, bool isStatic, std::unique_ptr<TypeAST> type, const std::string &name,
		             std::unique_ptr<ExprAST> initializer)
			: access(access), isStatic(isStatic), type(std::move(type)), name(name), initializer(std::move(initializer)) {}

		Access getAccess() const { return access; }
		bool getIsStatic() const { return isStatic; }
		const TypeAST *getType() const { return type.get(); }
		const std::string &getName() const { return name; }
		ExprAST *getInitializer() const { return initializer.get(); }

	private:
		Access access;
		bool isStatic;
		std::unique_ptr<TypeAST> type;
		std::string name;
		std::unique_ptr<ExprAST> initializer;
};

class MethodImplAST {
	public:
		MethodImplAST() = default;
		MethodImplAST(
				Access access,
				std::unique_ptr<TypeAST> returnType,
				const std::string &name,
				std::vector<std::unique_ptr<TypedIdentifierAST>> params,
				std::vector<std::unique_ptr<StmtAST>> body,
				bool isStatic = false,
				bool isFinal = false,
				std::vector<std::string> typeParameters = {})
				: access(access), returnType(std::move(returnType)), name(name), params(std::move(params)), body(std::move(body)),
				  isStatic(isStatic), isFinal(isFinal), typeParameters(std::move(typeParameters)) {}

		Access getAccess() const { return access; }
		bool getIsStatic() const { return isStatic; }
		// A final method can't be overridden.
		bool getIsFinal() const { return isFinal; }
		const TypeAST *getReturnType() const { return returnType.get(); }
		const std::string &getName() const { return name; }
		const std::vector<std::unique_ptr<TypedIdentifierAST>> &getParams() const { return params; }
		const std::vector<std::unique_ptr<StmtAST>> &getBody() const { return body; }
		// A generic method `T name<T, U>(...)` lists its type parameters; the
		// code generator asks the parser for an instance, with the type
		// parameters replaced, for each set of type arguments a call infers.
		const std::vector<std::string> &getTypeParameters() const { return typeParameters; }
		llvm::Value *codegen(CodeGenerator& generator);

	private:
		Access access = Access::Private;
		std::unique_ptr<TypeAST> returnType;
		std::string name;
		std::vector<std::unique_ptr<TypedIdentifierAST>> params;
		std::vector<std::unique_ptr<StmtAST>> body;
		bool isStatic = false;
		bool isFinal = false;
		std::vector<std::string> typeParameters;
};

// A class. Its constructors are void methods named after the class; without
// any, the class has an implicit constructor without parameters.
// `supertypeNames` is its ':' list: the superclass, if any, comes first.
// An abstract class can't be created with `new`; a final class can't be
// extended. A generic class `Name<T, U>` lists its type parameters; the
// parser gives the code generator one ordinary class for each set of type
// arguments it is used with, named after them (`Name<i32, str>`).
class ClassAST : public ProgramAST {
	public:
		ClassAST(const std::string &name,
				std::vector<std::unique_ptr<FieldDeclAST>> fields,
				std::vector<std::unique_ptr<MethodImplAST>> methodImpls,
				std::vector<std::unique_ptr<MethodImplAST>> constructors,
				std::vector<std::string> supertypeNames = {},
				bool isAbstract = false,
				bool isFinal = false,
				std::unique_ptr<MethodImplAST> destructor = nullptr,
				std::vector<std::string> typeParameters = {})
			: name(name), fields(std::move(fields)), methodImpls(std::move(methodImpls)), constructors(std::move(constructors)),
			  supertypeNames(std::move(supertypeNames)), isAbstract(isAbstract), isFinal(isFinal), destructor(std::move(destructor)),
			  typeParameters(std::move(typeParameters)) {}

		const std::string &getName() const { return name; }
		const std::vector<std::unique_ptr<FieldDeclAST>> &getFields() const { return fields; }
		const std::vector<std::unique_ptr<MethodImplAST>> &getMethodImpls() const { return methodImpls; }
		const std::vector<std::unique_ptr<MethodImplAST>> &getConstructors() const { return constructors; }
		const std::vector<std::string> &getSupertypeNames() const { return supertypeNames; }
		bool getIsAbstract() const { return isAbstract; }
		bool getIsFinal() const { return isFinal; }
		// `~Name() { ... }`: a void method without parameters named `~Name`.
		// Null when the class declares none.
		MethodImplAST *getDestructor() const { return destructor.get(); }
		const std::vector<std::string> &getTypeParameters() const { return typeParameters; }
		// For an instance of a generic class: its type, `Box<i32>`, with the
		// type arguments. Null for any other class.
		const ClassTypeAST *getInstanceType() const { return instanceType.get(); }
		void setInstanceType(std::unique_ptr<ClassTypeAST> type) { instanceType = std::move(type); }
		llvm::Value *codegen(CodeGenerator& generator) override;

	private:
		std::string name;
		std::vector<std::unique_ptr<FieldDeclAST>> fields;
		std::vector<std::unique_ptr<MethodImplAST>> methodImpls;
		std::vector<std::unique_ptr<MethodImplAST>> constructors;
		std::vector<std::string> supertypeNames;
		bool isAbstract;
		bool isFinal;
		std::unique_ptr<MethodImplAST> destructor;
		std::vector<std::string> typeParameters;
		std::unique_ptr<ClassTypeAST> instanceType;
};

