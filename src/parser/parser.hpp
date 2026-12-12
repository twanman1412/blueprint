#pragma once

#include <deque>
#include <iostream>
#include <map>
#include <memory>
#include <set>

#include "../lexer/lexer.hpp"
#include "../ast/exprAST.hpp"
#include "../ast/stmtAST.hpp"
#include "../ast/classAST.hpp"

class CodeGenerator;

class Parser {
    public:
        Parser(Lexer lexer, bool verbose = false) : lexer(std::move(lexer)), verbose(verbose) {}
        ~Parser() = default;

		bool parse(CodeGenerator& generator);

		std::unique_ptr<ExprAST> parseExpression();
        std::unique_ptr<ExprAST> parseParenExpression();
		std::unique_ptr<ExprAST> parseBinaryExpression();
		std::unique_ptr<ExprAST> parseUnaryExpression();
		std::unique_ptr<ExprAST> parsePostfixExpression(std::unique_ptr<ExprAST> expr);
		std::unique_ptr<ExprAST> parseBinaryOpRHS(int maxLevel, std::unique_ptr<ExprAST> lhs);
		std::unique_ptr<ExprAST> parseRangeBound();

		std::unique_ptr<ExprAST> parsePrimaryExpression();
        std::unique_ptr<IntegerExprAST> parseIntegerValue();
        std::unique_ptr<FloatExprAST> parseFloatValue();
        std::unique_ptr<BoolExprAST> parseBoolValue();
        std::unique_ptr<CharExprAST> parseCharValue();
        std::unique_ptr<StrExprAST> parseStrValue();
		std::unique_ptr<ArrayLiteralExprAST> parseArrayLiteral();
		std::unique_ptr<ExprAST> parseNew();
		std::unique_ptr<ArrayNewExprAST> parseArrayNewRest(std::unique_ptr<TypeAST> elementType);
		std::unique_ptr<TypeAST> parseTypeSuffixes(std::unique_ptr<TypeAST> type);
		bool arrayTypeFollows();

        std::unique_ptr<IdentifierExprAST> parseIdentifier();
		std::unique_ptr<ExprAST> parseIdentifierRest(const std::string& name);

		std::unique_ptr<ClassAST> parseClassDefinition();
		bool parseClassMember(const std::string& className,
		                      std::vector<std::unique_ptr<FieldDeclAST>>& fields,
		                      std::vector<std::unique_ptr<MethodImplAST>>& methodImpls,
		                      std::vector<std::unique_ptr<MethodImplAST>>& constructors,
		                      std::unique_ptr<MethodImplAST>& destructor);
		bool parseFieldDeclaratorsRest(Access access, bool isStatic, std::unique_ptr<TypeAST> type, const std::string& firstName,
		                               std::vector<std::unique_ptr<FieldDeclAST>>& fields);
		std::unique_ptr<MethodImplAST> parseMethodRest(Access access, bool isStatic, bool isFinal, std::unique_ptr<TypeAST> returnType,
		                                               const std::string& methodName, std::vector<std::string> typeParameters = {});
		std::unique_ptr<MethodImplAST> parseConstructorRest(Access access, const std::string& className);
		std::unique_ptr<MethodImplAST> parseDestructor(Access access, const std::string& className);
		bool parseParameters(const std::string& owner, std::vector<std::unique_ptr<TypedIdentifierAST>>& params);
		bool parseBlockBody(const std::string& owner, std::vector<std::unique_ptr<StmtAST>>& body);
		std::unique_ptr<StmtAST> parseStatement();
		std::unique_ptr<StmtAST> parseSimpleStatement();
		std::unique_ptr<StmtAST> parseSimpleStatementRest(std::unique_ptr<ExprAST> expr);
		std::unique_ptr<StmtAST> parseSimpleStatementEnd(std::unique_ptr<ExprAST> expr);
		std::unique_ptr<CallExprAST> parseCallRest(std::unique_ptr<ExprAST> receiver, const std::string& name);
		std::unique_ptr<ExprAST> parseSuperRest();
		bool parseArguments(const std::string& callee, std::vector<std::unique_ptr<ExprAST>>& args);
		std::unique_ptr<StmtAST> parseReturnStatement();
		std::unique_ptr<TypeAST> parseVariableType();
		bool parseClassDeclarationType(const std::string& name, std::unique_ptr<TypeAST>& type);
		std::unique_ptr<TypeAST> parseClassTypeRest(const std::string& name);
		bool parseTypeParameters(const std::string& owner, const std::string& reserved, std::vector<std::string>& typeParameters);
		std::vector<std::string> scanMethodTypeParameters();
		std::unique_ptr<MethodImplAST> instantiateMethod(const MethodImplAST& method, const std::vector<std::unique_ptr<TypeAST>>& typeArguments,
		                                                 const std::string& instanceName, std::vector<std::unique_ptr<ClassAST>>& newClasses);
		bool instantiateGenericClasses(std::vector<std::unique_ptr<ClassAST>>& classes);
		std::unique_ptr<StmtAST> parseVariableDeclarationRest(std::unique_ptr<TypeAST> type, const std::string &name);
		std::unique_ptr<StmtAST> parseForColonRest(std::unique_ptr<TypeAST> type, const std::string &name);
		std::unique_ptr<StmtAST> parseDoWhileStatement();
		std::unique_ptr<StmtAST> parseForStatement();
		std::unique_ptr<StmtAST> parseSwitchStatement();
		std::unique_ptr<StmtAST> parseLoggerCall();

		void logln(const std::string &message) {
			if (verbose) {
				std::cout << message << std::endl;
			}
		}

    private:
        Lexer lexer;
		bool verbose = false;

		// Generics are compiled by monomorphization: a generic class is
		// parsed again for each set of type arguments it is used with, with
		// the type parameters replaced by them, which gives an ordinary class
		// named after the arguments (`Box<i32>`).
		struct GenericClass {
			std::vector<std::string> typeParameters;
			Lexer::Position start; // at the first token of the class
		};
		std::map<std::string, GenericClass> genericClasses;
		// `Name<args>` as used so far, in the order of first use; parsing an
		// instance can add more. A deque, so `instantiating` stays valid.
		struct GenericInstance {
			std::string name; // as spelled: "Box<i32>"
			std::string genericName;
			std::unique_ptr<TypeAST> type; // the ClassTypeAST, with the type arguments
			const std::vector<std::unique_ptr<TypeAST>>& typeArguments() const {
				return static_cast<const ClassTypeAST&>(*type).getTypeArguments();
			}
		};
		std::deque<GenericInstance> genericInstances;
		std::set<std::string> genericInstanceNames;
		size_t nextGenericInstance = 0; // the first that isn't parsed yet
		// The classes that aren't generic, and Object; filled by the first
		// call of instantiateGenericClasses.
		std::set<std::string> classNames;
		// The instance being parsed, null outside of one.
		const GenericInstance* instantiating = nullptr;
		// While a generic class is parsed: what each type parameter stands
		// for. Its type arguments in an instance; the parameter itself, as a
		// class type, while the generic class is first checked, when no
		// instances are recorded.
		std::map<std::string, std::unique_ptr<TypeAST>> typeArguments;
		bool recordInstances = true;
		// Where each generic method starts, with what the type parameters of
		// its class stand for there, so it can be parsed again for an instance.
		struct MethodTemplate {
			Lexer::Position start;
			std::string className;
			std::map<std::string, std::unique_ptr<TypeAST>> classTypeArguments;
		};
		std::map<const MethodImplAST*, MethodTemplate> methodTemplates;
		// While an instance of a generic method is parsed.
		bool instantiatingMethod = false;
		// The classes named without type arguments: none may be generic.
		std::set<std::string> plainClassNames;
};

namespace ParserUtils {

	inline static std::unique_ptr<TypeAST> getPrimitiveTypeFromToken(int16_t token) {
		switch (token) {
				case tok_i8:
					return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::INT8);
				case tok_i16:
					return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::INT16);
			case tok_i32:
				return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::INT32);
				case tok_i64:
					return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::INT64);
				case tok_u8:
					return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::UINT8);
				case tok_u16:
					return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::UINT16);
				case tok_u32:
					return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::UINT32);
				case tok_u64:
					return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::UINT64);
			case tok_f32:
				return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::FLOAT32);
				case tok_f64:
					return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::FLOAT64);
			case tok_fr32:
				return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::FRACTIONAL32);
			case tok_fr64:
				return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::FRACTIONAL64);
			case tok_bool:
				return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::BOOL);
			case tok_char:
				return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::CHAR);
			case tok_str:
				return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::STR);
			case tok_void:
				return std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::VOID);
			default:
				return nullptr;
		}
	}

	// `type?`, which is `type` itself when that is nullable already: a type
	// parameter T of a generic class can stand for a nullable type.
	inline static std::unique_ptr<TypeAST> makeNullable(std::unique_ptr<TypeAST> type) {
		if (dynamic_cast<const NullableTypeAST*>(type.get())) {
			return type;
		}
		return std::make_unique<NullableTypeAST>(std::move(type));
	}

	inline static std::unique_ptr<TypedIdentifierAST> makeTypedIdentifier(std::unique_ptr<TypeAST> type, const std::string &name) {
		return std::make_unique<TypedIdentifierAST>(std::move(type), name);
	}
}

