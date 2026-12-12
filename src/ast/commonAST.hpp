#pragma once

#include <string>
#include <memory>
#include <vector>

class TypeAST {
    public:
        virtual ~TypeAST() = default;
};

class PrimitiveTypeAST : public TypeAST {
    public:
        enum PrimitiveKind {
            INT8,
            INT16,
            INT32,
            INT64,
            UINT8,
            UINT16,
            UINT32,
            UINT64,
            FLOAT32,
            FLOAT64,
            FRACTIONAL32,
            FRACTIONAL64,
            BOOL,
            CHAR,
            STR,
			VOID,
        };

		PrimitiveTypeAST() = default;
        PrimitiveTypeAST(PrimitiveKind kind) : kind(kind) {}
        PrimitiveKind getKind() const { return kind; }

    private:
		PrimitiveKind kind;
};

class ArrayTypeAST : public TypeAST {
    public:
        ArrayTypeAST(std::unique_ptr<TypeAST> elementType) : elementType(std::move(elementType)) {}
        const TypeAST* getElementType() const { return elementType.get(); }
    private:
        std::unique_ptr<TypeAST> elementType;
};

// `T?`: a value of type T, or null.
class NullableTypeAST : public TypeAST {
    public:
        NullableTypeAST(std::unique_ptr<TypeAST> inner) : inner(std::move(inner)) {}
        const TypeAST* getInner() const { return inner.get(); }
    private:
        std::unique_ptr<TypeAST> inner;
};

// A class used as a type: `Counter c`. An instance of a generic class,
// `Box<i32>`, is named after its type arguments, and also keeps them.
class ClassTypeAST : public TypeAST {
    public:
        ClassTypeAST(const std::string& name) : name(name) {}
        ClassTypeAST(const std::string& name, const std::string& genericName, std::vector<std::unique_ptr<TypeAST>> typeArguments)
            : name(name), genericName(genericName), typeArguments(std::move(typeArguments)) {}
        const std::string& getName() const { return name; }
        // "Box" for `Box<i32>`; empty for a class that isn't an instance.
        const std::string& getGenericName() const { return genericName; }
        const std::vector<std::unique_ptr<TypeAST>>& getTypeArguments() const { return typeArguments; }
    private:
        std::string name;
        std::string genericName;
        std::vector<std::unique_ptr<TypeAST>> typeArguments;
};

// The name of a primitive type, as written: "i32", "str", ...
std::string getPrimitiveTypeName(PrimitiveTypeAST::PrimitiveKind kind);
// A type as written: "i32", "Counter?", "str[]".
std::string spellType(const TypeAST& type);
// A copy of `type`, for a second place that needs the same type.
std::unique_ptr<TypeAST> cloneType(const TypeAST& type);

class TypedIdentifierAST {
	public:
		TypedIdentifierAST(std::unique_ptr<TypeAST> type, const std::string &name)
			: type(std::move(type)), name(name) {}

		const TypeAST *getType() const { return type.get(); }
		const std::string &getName() const { return name; }

	private:
		std::unique_ptr<TypeAST> type;
		std::string name;
};
