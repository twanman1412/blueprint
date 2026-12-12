// Null safety: nullable types (`T?`), `null`, safe navigation (`?.`), the
// fallback operator (`??`), null tests and the narrowing they give, and `==`
// lifted to nullable values.
//
// A value of a type T is never null. A value of T? is represented like a T
// when T is a class or str, whose values are pointers: null is the null
// pointer. For a primitive T it is {i1 present, T value}, absent when
// `present` is false (the value is then 0).
//
// Code that needs a T never gets a T? from these functions: the places a
// nullable value comes from (variables, fields, call results, `?.` and `??`)
// report "may be null" unless they are generated for a T? (see
// codegenNullableValue). A null test narrows a local variable or parameter
// to T until it is assigned again (see conditionNarrowing).

#include <llvm/IR/Constants.h>

#include "CodeGenerator.hpp"
#include "../ast/exprAST.hpp"
#include "../ast/stmtAST.hpp"

bool CodeGenerator::isNullLiteral(const ExprAST* expr) const {
    return dynamic_cast<const NullExprAST*>(expr) != nullptr;
}

// Objects and str are pointers, so their null is the null pointer.
bool CodeGenerator::isPointerValueType(const ValueType& type) const {
    return type.objectClass || type.kind == PrimitiveTypeAST::STR;
}

llvm::Type* CodeGenerator::getNullableLLVMType(const ValueType& type) {
    if (isPointerValueType(type)) {
        return Builder.getPtrTy();
    }
    return llvm::StructType::get(TheContext, {Builder.getInt1Ty(), getLLVMType(type.kind)});
}

// The name of a type, as written in a program: "Coin", "i32?".
std::string CodeGenerator::valueTypeName(const ValueType& type) const {
    const std::string name = type.objectClass ? type.objectClass->name : getPrimitiveTypeName(type.kind);
    return type.nullable ? name + "?" : name;
}

// What a field holds: see ValueType.
CodeGenerator::ValueType CodeGenerator::fieldValueType(const ClassInfo::Field& field) const {
    ValueType type;
    type.objectClass = field.objectClass;
    type.kind = field.kind;
    type.nullable = field.nullable;
    return type;
}

llvm::Value* CodeGenerator::nullValue(const ValueType& type) {
    return llvm::Constant::getNullValue(getNullableLLVMType(type));
}

// The T? holding `value`, a T.
llvm::Value* CodeGenerator::wrapNullable(llvm::Value* value, const ValueType& type) {
    if (isPointerValueType(type)) {
        return value;
    }
    llvm::Value* nullable = Builder.CreateInsertValue(llvm::UndefValue::get(getNullableLLVMType(type)), Builder.getTrue(), 0);
    return Builder.CreateInsertValue(nullable, value, 1, "nullable");
}

// Whether `nullable`, a T?, holds a value.
llvm::Value* CodeGenerator::isPresent(llvm::Value* nullable, const ValueType& type) {
    if (isPointerValueType(type)) {
        return Builder.CreateIsNotNull(nullable, "present");
    }
    return Builder.CreateExtractValue(nullable, 0, "present");
}

// The T in `nullable`, a T? known to hold one.
llvm::Value* CodeGenerator::unwrapNullable(llvm::Value* nullable, const ValueType& type) {
    llvm::Value* value = isPointerValueType(type) ? nullable : Builder.CreateExtractValue(nullable, 1, "value");
    if (!type.objectClass) {
        setValuePrimitiveKind(value, type.kind);
    }
    return value;
}

// `nullable`, a T? of type `from`, as a T? of type `to`: an object of a
// subclass already is one, and a number converts to a wider one, whether it
// is present or not.
llvm::Value* CodeGenerator::convertNullable(llvm::Value* nullable, const ValueType& from, const ValueType& to) {
    if (from.objectClass || from.kind == to.kind) {
        return nullable;
    }
    llvm::Value* value = convertImplicitly(unwrapNullable(nullable, from), to.kind);
    if (!value) {
        return nullptr;
    }
    llvm::Value* converted = Builder.CreateInsertValue(llvm::UndefValue::get(getNullableLLVMType(to)), isPresent(nullable, from), 0);
    return Builder.CreateInsertValue(converted, value, 1, "nullable");
}

// The message for a value that may be null where one that can't is needed.
std::string CodeGenerator::mayBeNull(const std::string& what) const {
    return what + " may be null: test it with '!= null' first, or use '?.' or '??'";
}

// Why `expr`, which can't be null, needs no `what`: it was narrowed, or its
// type isn't nullable.
std::string CodeGenerator::cannotBeNull(ExprAST& expr, const std::string& what) const {
    const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&expr);
    if (identifier && nullableVariableType(identifier->getName())) {
        return "'" + identifier->getName() + "' can't be null here, since a null test or an assignment showed that it "
               "holds a value, so " + what + " isn't needed";
    }
    return "This value can't be null, so " + what + " isn't needed";
}

// The declared type of the local variable or parameter `name`, if it is
// nullable.
std::optional<CodeGenerator::ValueType> CodeGenerator::nullableVariableType(const std::string& name) const {
    auto it = NamedNullableTypes.find(name);
    if (it == NamedNullableTypes.end()) {
        return std::nullopt;
    }
    return it->second;
}

// The type of the member that `access` (a MemberExprAST or CallExprAST)
// names on a value of type `operand`, or nothing if it has none. For `?.`.
std::optional<CodeGenerator::ValueType> CodeGenerator::memberTypeOf(const ValueType& operand, ExprAST& access) {
    if (auto* member = dynamic_cast<MemberExprAST*>(&access)) {
        if (operand.objectClass) {
            if (const ClassInfo::Field* field = lookupField(*operand.objectClass, member->getMember())) {
                return fieldValueType(*field);
            }
            return std::nullopt;
        }
        if (operand.kind == PrimitiveTypeAST::STR && member->getMember() == "length") {
            ValueType length;
            length.kind = PrimitiveTypeAST::UINT32;
            return length;
        }
        return std::nullopt;
    }
    auto* call = dynamic_cast<CallExprAST*>(&access);
    if (!call || !operand.objectClass) {
        return std::nullopt;
    }
    for (const ClassInfo::Method* method : lookupMethods(*operand.objectClass, call->getName())) {
        if (method->params().size() == call->getArgs().size()) {
            return valueTypeOf(method->ast->getReturnType());
        }
    }
    return std::nullopt;
}

// The type of `expr` if it is nullable, a T? (null itself aside: see
// isNullLiteral), or nothing if it can't be null. A variable narrowed by a
// null test can't, unless `ignoreNarrowing`. Generates no code.
std::optional<CodeGenerator::ValueType> CodeGenerator::nullableTypeOfExpr(ExprAST& expr, bool ignoreNarrowing) {
    if (const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&expr)) {
        const std::string& name = identifier->getName();
        if (getNamedValue(name)) {
            if (!ignoreNarrowing && NarrowedVariables.count(name)) {
                return std::nullopt;
            }
            return nullableVariableType(name);
        }
        const ClassInfo::Field* field = findField(name);
        return field && field->nullable ? std::optional<ValueType>(fieldValueType(*field)) : std::nullopt;
    }
    if (auto* member = dynamic_cast<MemberExprAST*>(&expr)) {
        const ClassInfo* owner = nullptr;
        bool isClassName = false;
        if (!memberOwnerOf(*member->getOperand(), owner, isClassName)) {
            return std::nullopt;
        }
        const ClassInfo::Field* field = lookupField(*owner, member->getMember());
        return field && field->nullable ? std::optional<ValueType>(fieldValueType(*field)) : std::nullopt;
    }
    if (auto* element = dynamic_cast<IndexExprAST*>(&expr)) {
        std::optional<ValueType> type = elementTypeOf(*element);
        return type && type->nullable ? type : std::nullopt;
    }
    if (auto* call = dynamic_cast<CallExprAST*>(&expr)) {
        const ClassInfo* owner = CurrentClass;
        bool isClassName = false;
        if (call->getName()[0] == '~' || (call->getReceiver() && !memberOwnerOf(*call->getReceiver(), owner, isClassName)) || !owner) {
            return std::nullopt;
        }
        // Overloads with as many parameters as there are arguments return the
        // same type (see declareClassMembers), so any of them tells.
        if (const ClassInfo::Method* method = sizedMethod(*call, *owner)) {
            const ValueType result = valueTypeOf(method->ast->getReturnType());
            return result.nullable ? std::optional<ValueType>(result) : std::nullopt;
        }
        return std::nullopt;
    }
    if (auto* safeNavigation = dynamic_cast<SafeNavExprAST*>(&expr)) {
        ValueType operand;
        if (std::optional<ValueType> nullable = nullableTypeOfExpr(*safeNavigation->getOperand(), true)) {
            operand = *nullable;
        } else if (!(operand.objectClass = objectClassOf(*safeNavigation->getOperand()))) {
            return std::nullopt;
        }
        operand.nullable = false;
        std::optional<ValueType> member = memberTypeOf(operand, *safeNavigation->getAccess());
        if (!member || (!member->objectClass && member->kind == PrimitiveTypeAST::VOID)) {
            return std::nullopt;
        }
        member->nullable = true;
        return member;
    }
    if (auto* test = dynamic_cast<TypeTestExprAST*>(&expr); test && test->getKind() == TypeTestExprAST::AS) {
        auto target = Classes.find(test->getClassName());
        if (target == Classes.end()) {
            return std::nullopt;
        }
        ValueType type;
        type.objectClass = &target->second;
        type.nullable = true;
        return type;
    }
    if (auto* coalesce = dynamic_cast<CoalesceExprAST*>(&expr)) {
        if (isNullLiteral(coalesce->getRHS()) || nullableTypeOfExpr(*coalesce->getRHS())) {
            return nullableTypeOfExpr(*coalesce->getLHS());
        }
        return std::nullopt;
    }
    return std::nullopt;
}

// Generates `expr` for a place of the nullable type `type`: a T? variable,
// field, parameter or method result. `expr` may be null, a T? of a type that
// converts to `type` (a subclass, or a wider number), or a T, which becomes a
// T? holding it. An object is a reference of its own (see
// codegenObjectValue), or null.
llvm::Value* CodeGenerator::codegenNullableValue(ExprAST& expr, const ValueType& type) {
    if (isNullLiteral(&expr)) {
        return nullValue(type);
    }
    if (std::optional<ValueType> source = nullableTypeOfExpr(expr)) {
        const bool converts = type.objectClass
            ? source->objectClass && isSubclassOf(source->objectClass, *type.objectClass)
            : !source->objectClass && (source->kind == type.kind
                                       || (source->kind != PrimitiveTypeAST::STR && type.kind != PrimitiveTypeAST::STR
                                           && isLosslessWidening(source->kind, type.kind)));
        if (!converts) {
            return logError(("Cannot convert " + valueTypeName(*source) + " to " + valueTypeName(type)).c_str());
        }
        llvm::Value* raw = codegenRawNullable(expr, *source);
        return raw ? convertNullable(raw, *source, type) : nullptr;
    }
    if (type.objectClass) {
        return codegenObjectValue(expr, *type.objectClass);
    }
    llvm::Value* value = codegenWithExpectedType(expr, type.kind);
    if (value) {
        value = convertImplicitly(value, type.kind);
    }
    return value ? wrapNullable(value, type) : nullptr;
}

// Generates `expr`, a T? of type `type` (see nullableTypeOfExpr), as it is.
llvm::Value* CodeGenerator::codegenRawNullable(ExprAST& expr, const ValueType& type) {
    if (const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&expr)) {
        const std::string& name = identifier->getName();
        llvm::Value* value = nullptr;
        if (llvm::AllocaInst* variable = getNamedValue(name)) {
            value = Builder.CreateLoad(getNullableLLVMType(type), variable, name + ".val");
        } else {
            const ClassInfo::Field* field = findField(name);
            if (!checkAccess(*field->owner, field->access, "Field '" + field->owner->name + "." + name + "'")) {
                return nullptr;
            }
            value = loadField(*CurrentClass, CurrentThis, name, *field, true, true);
        }
        if (value && type.objectClass) {
            emitRetain(value);
        }
        return value;
    }
    if (auto* member = dynamic_cast<MemberExprAST*>(&expr)) {
        const ClassInfo* owner = nullptr;
        llvm::Value* object = nullptr;
        bool owned = false;
        if (!codegenMemberOwner(*member->getOperand(), owner, object, owned)) {
            return nullptr;
        }
        const ClassInfo::Field* field = object ? findInstanceField(*owner, member->getMember())
                                               : findStaticField(owner->name, member->getMember());
        llvm::Value* value = field ? loadField(*owner, object, member->getMember(), *field, true, true) : nullptr;
        if (value && type.objectClass) {
            emitRetain(value); // before the owner goes, which may release the field
        }
        if (owned) {
            emitRelease(object);
        }
        return value;
    }
    if (auto* element = dynamic_cast<IndexExprAST*>(&expr)) {
        return codegenElement(*element, type);
    }
    if (auto* call = dynamic_cast<CallExprAST*>(&expr)) {
        return codegenCall(*call, true, true, true);
    }
    if (auto* safeNavigation = dynamic_cast<SafeNavExprAST*>(&expr)) {
        return codegenSafeNavigation(*safeNavigation, true);
    }
    if (auto* coalesce = dynamic_cast<CoalesceExprAST*>(&expr)) {
        return codegenCoalesce(*coalesce, &type);
    }
    if (auto* test = dynamic_cast<TypeTestExprAST*>(&expr)) {
        return codegenTypeTest(*test);
    }
    return logError("Expected a nullable value");
}

// `operand?.access`: null if `operand` is null, and otherwise the member
// access on its value, as a T? (`a?.count` is an i32? for an i32 field, and
// so is `a?.next` for an i32? one). Without `valueUsed`, a method call whose
// result is discarded.
llvm::Value* CodeGenerator::codegenSafeNavigation(SafeNavExprAST& node, bool valueUsed) {
    std::optional<ValueType> operandType = nullableTypeOfExpr(*node.getOperand());
    if (!operandType) {
        if (isNullLiteral(node.getOperand())) {
            return logError("null has no members");
        }
        return logError((cannotBeNull(*node.getOperand(), "'?.'") + ": use '.'").c_str());
    }
    if (!isPointerValueType(*operandType)) {
        return logError(("A " + valueTypeName(*operandType) + " has no members: only objects and str have them").c_str());
    }
    ValueType inner = *operandType;
    inner.nullable = false;

    std::optional<ValueType> resultType;
    if (valueUsed) {
        resultType = memberTypeOf(inner, *node.getAccess());
        if (resultType && !resultType->objectClass && resultType->kind == PrimitiveTypeAST::VOID) {
            return logError("The method called with '?.' returns void, so its call has no value");
        }
        if (resultType) {
            resultType->nullable = true;
        }
    }

    llvm::Value* operand = codegenNullableValue(*node.getOperand(), *operandType);
    if (!operand) {
        return nullptr;
    }
    llvm::BasicBlock* presentBlock = llvm::BasicBlock::Create(TheContext, "safe.present", CurrentFunction);
    llvm::BasicBlock* absentBlock = llvm::BasicBlock::Create(TheContext, "safe.absent", CurrentFunction);
    llvm::BasicBlock* mergeBlock = llvm::BasicBlock::Create(TheContext, "safe.end", CurrentFunction);
    Builder.CreateCondBr(isPresent(operand, *operandType), presentBlock, absentBlock);

    Builder.SetInsertPoint(presentBlock);
    BoundPlaceholders[node.getPlaceholder()] = {unwrapNullable(operand, *operandType), inner};
    llvm::Value* value = nullptr;
    if (!valueUsed) {
        value = codegenCall(static_cast<CallExprAST&>(*node.getAccess()), false);
    } else if (resultType) {
        value = codegenNullableValue(*node.getAccess(), *resultType);
    } else if (node.getAccess()->codegen(*this)) { // reports the unknown member
        logError("Only fields, methods and the length of a str can follow '?.'");
    }
    BoundPlaceholders.erase(node.getPlaceholder());
    if (!value || (valueUsed && !resultType)) {
        return nullptr;
    }
    if (inner.objectClass) {
        emitRelease(operand);
    }
    llvm::BasicBlock* presentEnd = Builder.GetInsertBlock();
    Builder.CreateBr(mergeBlock);

    Builder.SetInsertPoint(absentBlock);
    Builder.CreateBr(mergeBlock);

    Builder.SetInsertPoint(mergeBlock);
    if (!valueUsed) {
        return llvm::ConstantInt::getTrue(TheContext);
    }
    llvm::PHINode* result = Builder.CreatePHI(getNullableLLVMType(*resultType), 2, "safe");
    result->addIncoming(value, presentEnd);
    result->addIncoming(nullValue(*resultType), absentBlock);
    return result;
}

// `lhs ?? rhs`: the value of `lhs` if it isn't null, and otherwise `rhs`,
// which is only evaluated then. With `nullableResult` (when `rhs` may be
// null itself), a T? of that type; without, a T: the value of `lhs`'s type
// that `rhs` converts to.
llvm::Value* CodeGenerator::codegenCoalesce(CoalesceExprAST& node, const ValueType* nullableResult) {
    std::optional<ValueType> leftType = nullableTypeOfExpr(*node.getLHS());
    if (!leftType) {
        if (isNullLiteral(node.getLHS())) {
            return logError("The left operand of '??' is null, so the result is always the right one");
        }
        return logError(cannotBeNull(*node.getLHS(), "'??'").c_str());
    }
    ValueType inner = *leftType;
    inner.nullable = false;

    llvm::Value* left = codegenNullableValue(*node.getLHS(), *leftType);
    if (!left) {
        return nullptr;
    }
    llvm::BasicBlock* presentBlock = llvm::BasicBlock::Create(TheContext, "coalesce.present", CurrentFunction);
    llvm::BasicBlock* absentBlock = llvm::BasicBlock::Create(TheContext, "coalesce.absent", CurrentFunction);
    llvm::BasicBlock* mergeBlock = llvm::BasicBlock::Create(TheContext, "coalesce.end", CurrentFunction);
    Builder.CreateCondBr(isPresent(left, *leftType), presentBlock, absentBlock);

    Builder.SetInsertPoint(presentBlock);
    llvm::Value* present = nullableResult ? left : unwrapNullable(left, *leftType);
    Builder.CreateBr(mergeBlock);

    Builder.SetInsertPoint(absentBlock);
    llvm::Value* fallback = nullptr;
    if (nullableResult) {
        fallback = codegenNullableValue(*node.getRHS(), *nullableResult);
    } else if (inner.objectClass) {
        fallback = codegenObjectValue(*node.getRHS(), *inner.objectClass);
    } else {
        fallback = codegenWithExpectedType(*node.getRHS(), inner.kind);
        if (fallback) {
            fallback = convertImplicitly(fallback, inner.kind);
        }
    }
    if (!fallback) {
        return nullptr;
    }
    llvm::BasicBlock* absentEnd = Builder.GetInsertBlock();
    Builder.CreateBr(mergeBlock);

    Builder.SetInsertPoint(mergeBlock);
    llvm::PHINode* result = Builder.CreatePHI(present->getType(), 2, "coalesce");
    result->addIncoming(present, presentBlock);
    result->addIncoming(fallback, absentEnd);
    if (!nullableResult && !inner.objectClass) {
        setValuePrimitiveKind(result, inner.kind);
    }
    return result;
}

llvm::Value* CodeGenerator::visit(NullExprAST&) {
    return logError("null can only go where a nullable type (T?) is expected");
}

llvm::Value* CodeGenerator::visit(PlaceholderExprAST& node) {
    auto bound = BoundPlaceholders.find(&node);
    if (bound == BoundPlaceholders.end()) {
        return logError("'?.' without a value");
    }
    if (bound->second.type.objectClass) {
        return reportObjectValue("The value before '?.'", *bound->second.type.objectClass);
    }
    return bound->second.value;
}

llvm::Value* CodeGenerator::visit(SafeNavExprAST& node) {
    if (!nullableTypeOfExpr(node)) {
        return codegenSafeNavigation(node, true); // reports what is wrong
    }
    return logError(mayBeNull("The result of '?.'").c_str());
}

llvm::Value* CodeGenerator::visit(CoalesceExprAST& node) {
    if (nullableTypeOfExpr(node)) {
        return logError(mayBeNull("The result of '??', whose right operand may be null,").c_str());
    }
    if (std::optional<ValueType> left = nullableTypeOfExpr(*node.getLHS()); left && left->objectClass) {
        return reportObjectValue("The result of '??'", *left->objectClass);
    }
    return codegenCoalesce(node, nullptr);
}

llvm::Value* CodeGenerator::visit(SafeCallStmtAST& node) {
    return codegenSafeNavigation(node.getCall(), false);
}

// `a == b` and `a != b` when either may be null. With `null` on one side, a
// null test of the other, which must have a nullable type (also when a test
// narrowed it). Otherwise `==` lifted to nullable values: two nulls are
// equal, a null and a value are not, and two values compare as usual.
llvm::Value* CodeGenerator::codegenNullableEquality(BinaryExprAST& node) {
    const bool equal = node.getOp() == BinaryExprAST::EQUAL;
    ExprAST& left = *node.getLHS();
    ExprAST& right = *node.getRHS();
    auto finish = [&](llvm::Value* same) {
        llvm::Value* result = equal ? same : Builder.CreateNot(same);
        setValuePrimitiveKind(result, PrimitiveTypeAST::BOOL);
        return result;
    };

    if (isNullLiteral(&left) || isNullLiteral(&right)) {
        if (isNullLiteral(&left) && isNullLiteral(&right)) {
            return logError("Comparing null with null is always true");
        }
        ExprAST& tested = isNullLiteral(&left) ? right : left;
        std::optional<ValueType> type = nullableTypeOfExpr(tested, true);
        if (!type && dynamic_cast<IdentifierExprAST*>(&tested)) {
            type = nullableVariableType(static_cast<IdentifierExprAST&>(tested).getName());
        }
        if (!type) {
            return logError(cannotBeNull(tested, "comparing it with null (always " + std::string(equal ? "false" : "true") + ")")
                                .c_str());
        }
        llvm::Value* value = nullptr;
        const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&tested);
        const bool local = identifier && getNamedValue(identifier->getName());
        if (local) {
            // A narrowed variable is still tested as what it holds.
            value = Builder.CreateLoad(getNullableLLVMType(*type), getNamedValue(identifier->getName()), identifier->getName() + ".val");
        } else {
            value = codegenNullableValue(tested, *type);
        }
        if (!value) {
            return nullptr;
        }
        llvm::Value* present = isPresent(value, *type);
        if (type->objectClass && !local) {
            emitRelease(value);
        }
        return finish(Builder.CreateNot(present, "is.null"));
    }

    // Lifted ==: each side as a T? of a common type.
    std::optional<ValueType> leftType = nullableTypeOfExpr(left);
    std::optional<ValueType> rightType = nullableTypeOfExpr(right);
    auto typeOf = [&](ExprAST& side, const std::optional<ValueType>& nullable) -> std::optional<ValueType> {
        if (nullable) {
            return nullable;
        }
        ValueType type;
        type.nullable = true;
        if ((type.objectClass = objectClassOf(side))) {
            return type;
        }
        return std::nullopt; // a primitive value: its kind is only known once generated
    };
    std::optional<ValueType> leftSide = typeOf(left, leftType);
    std::optional<ValueType> rightSide = typeOf(right, rightType);
    const ValueType& known = leftSide ? *leftSide : *rightSide;
    if (known.objectClass) {
        const ClassInfo* leftClass = leftSide ? leftSide->objectClass : nullptr;
        const ClassInfo* rightClass = rightSide ? rightSide->objectClass : nullptr;
        if (!leftClass || !rightClass) {
            return logError(("Cannot compare an object of class '" + known.objectClass->name
                             + "' with a value that isn't an object").c_str());
        }
        if (!isSubclassOf(leftClass, *rightClass) && !isSubclassOf(rightClass, *leftClass)) {
            return logError(("Cannot compare objects of classes '" + leftClass->name + "' and '" + rightClass->name
                             + "': neither is a subclass of the other, so they are never the same object").c_str());
        }
        llvm::Value* leftValue = codegenNullableValue(left, *leftSide);
        llvm::Value* rightValue = leftValue ? codegenNullableValue(right, *rightSide) : nullptr;
        if (!rightValue) {
            return nullptr;
        }
        llvm::Value* same = Builder.CreateICmpEQ(leftValue, rightValue, "same");
        emitRelease(leftValue);
        emitRelease(rightValue);
        return finish(same);
    }
    if (known.kind == PrimitiveTypeAST::STR) {
        return logError("str values can't be compared with == yet, so neither can str? values");
    }
    if (isFractionalPrimitiveKind(known.kind)) {
        return logError("Fractional values can't be compared with == when one of them may be null, so far");
    }

    // A primitive side that isn't nullable: generated (a constant takes the
    // other side's type), then made a T?.
    auto generateSide = [&](ExprAST& side, const std::optional<ValueType>& type, PrimitiveTypeAST::PrimitiveKind otherKind,
                            PrimitiveTypeAST::PrimitiveKind& kind) -> llvm::Value* {
        if (type) {
            kind = type->kind;
            return codegenNullableValue(side, *type);
        }
        llvm::Value* value = codegenWithExpectedType(side, otherKind);
        if (!value) {
            return nullptr;
        }
        kind = inferPrimitiveKind(value);
        ValueType wrapped;
        wrapped.kind = kind;
        wrapped.nullable = true;
        return wrapNullable(value, wrapped);
    };
    PrimitiveTypeAST::PrimitiveKind leftKind = PrimitiveTypeAST::VOID;
    PrimitiveTypeAST::PrimitiveKind rightKind = PrimitiveTypeAST::VOID;
    llvm::Value* leftValue = generateSide(left, leftType, rightType ? rightType->kind : known.kind, leftKind);
    llvm::Value* rightValue = leftValue ? generateSide(right, rightType, leftKind, rightKind) : nullptr;
    if (!rightValue) {
        return nullptr;
    }
    PrimitiveTypeAST::PrimitiveKind common = leftKind;
    if (leftKind != rightKind) {
        if (isLosslessWidening(leftKind, rightKind)) {
            common = rightKind;
        } else if (!isLosslessWidening(rightKind, leftKind)) {
            return logError(("Cannot compare " + getPrimitiveTypeName(leftKind) + "? with " + getPrimitiveTypeName(rightKind)
                             + "?: neither type converts to the other").c_str());
        }
    }
    auto valueOf = [&](llvm::Value* nullable, PrimitiveTypeAST::PrimitiveKind kind) {
        ValueType type;
        type.kind = kind;
        type.nullable = true;
        return convertImplicitly(unwrapNullable(nullable, type), common);
    };
    ValueType leftNullable;
    leftNullable.kind = leftKind;
    ValueType rightNullable;
    rightNullable.kind = rightKind;
    llvm::Value* leftPresent = isPresent(leftValue, leftNullable);
    llvm::Value* rightPresent = isPresent(rightValue, rightNullable);
    llvm::Value* a = valueOf(leftValue, leftKind);
    llvm::Value* b = valueOf(rightValue, rightKind);
    if (!a || !b) {
        return nullptr;
    }
    llvm::Value* sameValue = a->getType()->isFloatingPointTy() ? Builder.CreateFCmpOEQ(a, b) : Builder.CreateICmpEQ(a, b);
    llvm::Value* bothPresent = Builder.CreateAnd(leftPresent, rightPresent);
    llvm::Value* bothAbsent = Builder.CreateNot(Builder.CreateOr(leftPresent, rightPresent));
    return finish(Builder.CreateOr(Builder.CreateAnd(bothPresent, sameValue), bothAbsent, "same"));
}

// Whether `==` / `!=` in `node` involves null: a null literal, or a side that
// may be null.
bool CodeGenerator::involvesNull(BinaryExprAST& node) {
    return isNullLiteral(node.getLHS()) || isNullLiteral(node.getRHS()) || nullableTypeOfExpr(*node.getLHS())
        || nullableTypeOfExpr(*node.getRHS());
}

// What `condition` tells about null: the local variables and parameters it
// shows aren't null when it is true, and those when it is false. From
// `x != null`, `x == null`, `!`, `&&` and `||`.
void CodeGenerator::conditionNarrowing(ExprAST& condition, std::set<std::string>& whenTrue, std::set<std::string>& whenFalse) {
    whenTrue.clear();
    whenFalse.clear();
    if (auto* unary = dynamic_cast<UnaryExprAST*>(&condition); unary && unary->getOp() == UnaryExprAST::LOGICAL_NOT) {
        conditionNarrowing(*unary->getOperand(), whenFalse, whenTrue);
        return;
    }
    // `x instanceof C` is false for null.
    if (auto* test = dynamic_cast<TypeTestExprAST*>(&condition); test && test->getKind() == TypeTestExprAST::INSTANCEOF) {
        const auto* identifier = dynamic_cast<const IdentifierExprAST*>(test->getOperand());
        if (identifier && getNamedValue(identifier->getName()) && nullableVariableType(identifier->getName())) {
            whenTrue.insert(identifier->getName());
        }
        return;
    }
    auto* binary = dynamic_cast<BinaryExprAST*>(&condition);
    if (!binary) {
        return;
    }
    const int op = binary->getOp();
    if (op == BinaryExprAST::EQUAL || op == BinaryExprAST::NOT_EQUAL) {
        ExprAST* tested = isNullLiteral(binary->getLHS()) ? binary->getRHS()
                        : isNullLiteral(binary->getRHS()) ? binary->getLHS() : nullptr;
        const auto* identifier = dynamic_cast<const IdentifierExprAST*>(tested);
        if (identifier && getNamedValue(identifier->getName()) && nullableVariableType(identifier->getName())) {
            (op == BinaryExprAST::NOT_EQUAL ? whenTrue : whenFalse).insert(identifier->getName());
        }
        return;
    }
    if (op != BinaryExprAST::LOGICAL_AND && op != BinaryExprAST::LOGICAL_OR) {
        return;
    }
    std::set<std::string> leftTrue, leftFalse, rightTrue, rightFalse;
    conditionNarrowing(*binary->getLHS(), leftTrue, leftFalse);
    conditionNarrowing(*binary->getRHS(), rightTrue, rightFalse);
    auto unite = [](std::set<std::string> a, const std::set<std::string>& b) {
        a.insert(b.begin(), b.end());
        return a;
    };
    auto intersect = [](const std::set<std::string>& a, const std::set<std::string>& b) {
        std::set<std::string> both;
        std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::inserter(both, both.begin()));
        return both;
    };
    if (op == BinaryExprAST::LOGICAL_AND) {
        // True: both are. False: the left is, or the left is true and the right false.
        whenTrue = unite(leftTrue, rightTrue);
        whenFalse = intersect(leftFalse, unite(leftTrue, rightFalse));
    } else {
        whenTrue = intersect(leftTrue, unite(leftFalse, rightTrue));
        whenFalse = unite(leftFalse, rightFalse);
    }
}

// After `name = value;` on a nullable local variable or parameter: narrowed
// if `value` can't be null, and no longer otherwise.
void CodeGenerator::narrowAfterAssignment(const std::string& name, ExprAST& value) {
    if (!getNamedValue(name) || !nullableVariableType(name)) {
        return;
    }
    if (isNullLiteral(&value) || nullableTypeOfExpr(value)) {
        NarrowedVariables.erase(name);
    } else {
        NarrowedVariables.insert(name);
    }
}

namespace {

void collectAssigned(const StmtAST* statement, std::set<std::string>& names);

void collectAssignedAll(const std::vector<std::unique_ptr<StmtAST>>& statements, std::set<std::string>& names) {
    for (const auto& statement : statements) {
        collectAssigned(statement.get(), names);
    }
}

void collectAssigned(const StmtAST* statement, std::set<std::string>& names) {
    if (!statement) {
        return;
    }
    if (const auto* assignment = dynamic_cast<const AssignmentStmtAST*>(statement)) {
        if (!assignment->getObject()) {
            names.insert(assignment->getName());
        }
    } else if (const auto* declaration = dynamic_cast<const VarDeclStmtAST*>(statement)) {
        names.insert(declaration->getName()); // hides a variable of the same name
    } else if (const auto* block = dynamic_cast<const BlockStmtAST*>(statement)) {
        collectAssignedAll(block->getStatements(), names);
    } else if (const auto* ifStatement = dynamic_cast<const IfStmtAST*>(statement)) {
        collectAssigned(ifStatement->getThenStmt(), names);
        collectAssigned(ifStatement->getElseStmt(), names);
    } else if (const auto* whileStatement = dynamic_cast<const WhileStmtAST*>(statement)) {
        collectAssigned(whileStatement->getBody(), names);
    } else if (const auto* doWhile = dynamic_cast<const DoWhileStmtAST*>(statement)) {
        collectAssigned(doWhile->getBody(), names);
    } else if (const auto* forStatement = dynamic_cast<const ForStmtAST*>(statement)) {
        collectAssigned(forStatement->getInit(), names);
        collectAssigned(forStatement->getUpdate(), names);
        collectAssigned(forStatement->getBody(), names);
    } else if (const auto* rangeFor = dynamic_cast<const RangeForStmtAST*>(statement)) {
        names.insert(rangeFor->getName());
        collectAssigned(rangeFor->getBody(), names);
    } else if (const auto* forEach = dynamic_cast<const ForEachStmtAST*>(statement)) {
        names.insert(forEach->getName());
        collectAssigned(forEach->getBody(), names);
    } else if (const auto* switchStatement = dynamic_cast<const SwitchStmtAST*>(statement)) {
        for (const auto& section : switchStatement->getSections()) {
            collectAssignedAll(section.statements, names);
        }
    }
}

// Whether `statement`, a loop's body, has a `break` that leaves the loop.
bool breaksOut(const StmtAST* statement) {
    if (!statement) {
        return false;
    }
    if (dynamic_cast<const BreakStmtAST*>(statement)) {
        return true;
    }
    if (const auto* block = dynamic_cast<const BlockStmtAST*>(statement)) {
        return std::any_of(block->getStatements().begin(), block->getStatements().end(),
                           [](const auto& inner) { return breaksOut(inner.get()); });
    }
    if (const auto* ifStatement = dynamic_cast<const IfStmtAST*>(statement)) {
        return breaksOut(ifStatement->getThenStmt()) || breaksOut(ifStatement->getElseStmt());
    }
    return false; // a break in a nested loop or switch leaves only that
}

} // namespace

// The variables that `statement` may assign or declare anywhere in it: a loop
// can't keep them narrowed, since a later pass may see the assignment.
std::set<std::string> CodeGenerator::assignedVariables(const StmtAST& statement) {
    std::set<std::string> names;
    collectAssigned(&statement, names);
    return names;
}

bool CodeGenerator::loopBreaksOut(const StmtAST& body) {
    return breaksOut(&body);
}
