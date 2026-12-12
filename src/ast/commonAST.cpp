#include "commonAST.hpp"

std::string getPrimitiveTypeName(PrimitiveTypeAST::PrimitiveKind kind) {
    switch (kind) {
        case PrimitiveTypeAST::INT8: return "i8";
        case PrimitiveTypeAST::INT16: return "i16";
        case PrimitiveTypeAST::INT32: return "i32";
        case PrimitiveTypeAST::INT64: return "i64";
        case PrimitiveTypeAST::UINT8: return "u8";
        case PrimitiveTypeAST::UINT16: return "u16";
        case PrimitiveTypeAST::UINT32: return "u32";
        case PrimitiveTypeAST::UINT64: return "u64";
        case PrimitiveTypeAST::FLOAT32: return "f32";
        case PrimitiveTypeAST::FLOAT64: return "f64";
        case PrimitiveTypeAST::FRACTIONAL32: return "fr32";
        case PrimitiveTypeAST::FRACTIONAL64: return "fr64";
        case PrimitiveTypeAST::BOOL: return "bool";
        case PrimitiveTypeAST::CHAR: return "char";
        case PrimitiveTypeAST::STR: return "str";
        case PrimitiveTypeAST::VOID: return "void";
    }
    return "unknown";
}

std::string spellType(const TypeAST& type) {
    if (const auto* nullableType = dynamic_cast<const NullableTypeAST*>(&type)) {
        return spellType(*nullableType->getInner()) + "?";
    }
    if (const auto* classType = dynamic_cast<const ClassTypeAST*>(&type)) {
        return classType->getName();
    }
    if (const auto* arrayType = dynamic_cast<const ArrayTypeAST*>(&type)) {
        return spellType(*arrayType->getElementType()) + "[]";
    }
    const auto* primitiveType = dynamic_cast<const PrimitiveTypeAST*>(&type);
    return primitiveType ? getPrimitiveTypeName(primitiveType->getKind()) : "?";
}

std::unique_ptr<TypeAST> cloneType(const TypeAST& type) {
    if (const auto* nullableType = dynamic_cast<const NullableTypeAST*>(&type)) {
        return std::make_unique<NullableTypeAST>(cloneType(*nullableType->getInner()));
    }
    if (const auto* classType = dynamic_cast<const ClassTypeAST*>(&type)) {
        std::vector<std::unique_ptr<TypeAST>> typeArguments;
        for (const auto& argument : classType->getTypeArguments()) {
            typeArguments.push_back(cloneType(*argument));
        }
        return std::make_unique<ClassTypeAST>(classType->getName(), classType->getGenericName(), std::move(typeArguments));
    }
    if (const auto* arrayType = dynamic_cast<const ArrayTypeAST*>(&type)) {
        return std::make_unique<ArrayTypeAST>(cloneType(*arrayType->getElementType()));
    }
    return std::make_unique<PrimitiveTypeAST>(static_cast<const PrimitiveTypeAST&>(type).getKind());
}
