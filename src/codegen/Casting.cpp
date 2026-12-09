// Casting along class hierarchies: `x instanceof C`, `x as C` and the
// checked downcast `(C) x`, and `(T) x` on a nullable value, which asserts
// that it isn't null. A cast that fails aborts.
//
// Every vtable links to the vtable of the superclass (VtableSlot SuperSlot),
// so an object is one of class C when C's vtable is on the chain from the
// vtable of the object's class.

#include <llvm/IR/Constants.h>

#include "CodeGenerator.hpp"
#include "../ast/exprAST.hpp"

// i1 bp.instanceof(ptr object, ptr vtable): whether `object` is one of the
// class whose vtable is `vtable`, or of a subclass; false for null.
llvm::Function* CodeGenerator::getInstanceOfFunction() {
    auto* type = llvm::FunctionType::get(Builder.getInt1Ty(), {Builder.getPtrTy(), Builder.getPtrTy()}, false);
    return getOrCreateRuntimeFunction("bp.instanceof", type, [&](llvm::Function* function, llvm::IRBuilder<>& b) {
        llvm::Value* object = function->getArg(0);
        llvm::Value* target = function->getArg(1);
        llvm::BasicBlock* loop = llvm::BasicBlock::Create(TheContext, "loop", function);
        llvm::BasicBlock* next = llvm::BasicBlock::Create(TheContext, "next", function);
        llvm::BasicBlock* yes = llvm::BasicBlock::Create(TheContext, "yes", function);
        llvm::BasicBlock* no = llvm::BasicBlock::Create(TheContext, "no", function);
        llvm::BasicBlock* start = llvm::BasicBlock::Create(TheContext, "start", function);
        b.CreateCondBr(b.CreateIsNull(object), no, start);

        b.SetInsertPoint(start);
        llvm::Value* first = b.CreateLoad(b.getPtrTy(), object, "vtable"); // the header starts with it
        b.CreateBr(loop);

        b.SetInsertPoint(loop);
        llvm::PHINode* vtable = b.CreatePHI(b.getPtrTy(), 2, "class");
        vtable->addIncoming(first, start);
        b.CreateCondBr(b.CreateICmpEQ(vtable, target), yes, next);

        b.SetInsertPoint(next);
        llvm::Value* super = b.CreateLoad(b.getPtrTy(), b.CreateConstInBoundsGEP1_32(b.getPtrTy(), vtable, SuperSlot), "super");
        vtable->addIncoming(super, next);
        b.CreateCondBr(b.CreateIsNull(super), no, loop);

        b.SetInsertPoint(yes);
        b.CreateRet(b.getTrue());
        b.SetInsertPoint(no);
        b.CreateRet(b.getFalse());
    });
}

// The class of the object `operand` gives for a cast or type test `what` to
// class `target`, as a nullable type (whether or not it may be null), and
// whether it may be null. Reports an error unless it is an object whose
// class is related to `target`; `downcast` tells whether `target` is a
// subclass of it, so that the test is needed.
bool CodeGenerator::castOperandType(ExprAST& operand, const std::string& what, const ClassInfo& target,
                                    ValueType& type, bool& mayBeNull, bool& downcast) {
    if (isNullLiteral(&operand)) {
        logError(("null in " + what + ": null is never an object of a class").c_str());
        return false;
    }
    std::optional<ValueType> nullable = nullableTypeOfExpr(operand);
    mayBeNull = nullable.has_value();
    type.objectClass = nullable ? nullable->objectClass : objectClassOf(operand);
    type.nullable = true;
    if (!type.objectClass) {
        if (nullable || operand.codegen(*this)) { // an unknown name reports itself
            logError((what + " needs an object, of a class related to '" + target.name + "'").c_str());
        }
        return false;
    }
    downcast = type.objectClass != &target && isSubclassOf(&target, *type.objectClass);
    if (!downcast && !isSubclassOf(type.objectClass, target)) {
        logError(("Classes '" + type.objectClass->name + "' and '" + target.name + "' are unrelated: neither is a subclass "
                  "of the other, so an object of class '" + type.objectClass->name + "' is never one of class '" + target.name
                  + "' (" + what + ")").c_str());
        return false;
    }
    return true;
}

// The class named by a cast or type test, or null (reported) if none.
const CodeGenerator::ClassInfo* CodeGenerator::castTargetClass(const std::string& name) {
    auto target = Classes.find(name);
    if (target == Classes.end()) {
        logError(("Unknown class '" + name + "'").c_str());
        return nullptr;
    }
    return &target->second;
}

// `operand instanceof C` (a bool), and `operand as C` (a C?, a reference of
// its own or null). Both test at runtime, so `C` must be a subclass of the
// operand's class: for its class or a superclass the answer is already
// known, which is an error (for a nullable operand, test it with `!= null`).
//
// The class tested for, and in `type` that of the operand; null (reported)
// if the test is wrong or not needed. Generates no code.
const CodeGenerator::ClassInfo* CodeGenerator::checkTypeTest(TypeTestExprAST& node, ValueType& type) {
    const bool isAs = node.getKind() == TypeTestExprAST::AS;
    const std::string what = std::string(isAs ? "'as " : "'instanceof ") + node.getClassName() + "'";
    const ClassInfo* target = castTargetClass(node.getClassName());
    bool mayBeNull = false;
    bool downcast = false;
    if (!target || !castOperandType(*node.getOperand(), what, *target, type, mayBeNull, downcast)) {
        return nullptr;
    }
    if (!downcast) {
        const std::string known = "an object of class '" + type.objectClass->name + "' always is one of class '" + target->name + "'";
        logError((what + " isn't needed: " + known + (mayBeNull && !isAs ? ", so test it with '!= null'" : "")).c_str());
        return nullptr;
    }
    return target;
}

llvm::Value* CodeGenerator::codegenTypeTest(TypeTestExprAST& node) {
    const bool isAs = node.getKind() == TypeTestExprAST::AS;
    ValueType type;
    const ClassInfo* target = checkTypeTest(node, type);
    if (!target) {
        return nullptr;
    }
    llvm::Value* object = codegenNullableValue(*node.getOperand(), type);
    if (!object) {
        return nullptr;
    }
    llvm::Value* isInstance = Builder.CreateCall(getInstanceOfFunction(), {object, target->vtable}, "instanceof");
    if (!isAs) {
        emitRelease(object);
        setValuePrimitiveKind(isInstance, PrimitiveTypeAST::BOOL);
        return isInstance;
    }
    llvm::Value* null = llvm::ConstantPointerNull::get(Builder.getPtrTy());
    emitRelease(Builder.CreateSelect(isInstance, null, object)); // an object of another class isn't kept
    return Builder.CreateSelect(isInstance, object, null, "as");
}

llvm::Value* CodeGenerator::visit(TypeTestExprAST& node) {
    if (node.getKind() == TypeTestExprAST::AS) {
        ValueType type;
        if (!checkTypeTest(node, type)) {
            return nullptr;
        }
        return logError(mayBeNull("The result of 'as " + node.getClassName() + "'").c_str());
    }
    return codegenTypeTest(node);
}

// `(C) operand` for a class C: the object, a reference of its own. A
// downcast aborts unless the object is one of class C, and a nullable
// operand aborts if it is null. For an operand that already is a C and can't
// be null, the cast isn't needed, which is an error.
llvm::Value* CodeGenerator::codegenClassCast(CastExprAST& node) {
    const std::string targetName = static_cast<const ClassTypeAST*>(node.getType())->getName();
    const std::string what = "the cast '(" + targetName + ")'";
    const ClassInfo* target = castTargetClass(targetName);
    ValueType type;
    bool mayBeNull = false;
    bool downcast = false;
    if (!target || !castOperandType(*node.getOperand(), what, *target, type, mayBeNull, downcast)) {
        return nullptr;
    }
    if (!downcast && !mayBeNull) {
        return logError(("The cast '(" + targetName + ")' isn't needed: an object of class '" + type.objectClass->name
                         + "' already is one of class '" + targetName + "'").c_str());
    }
    llvm::Value* object = codegenNullableValue(*node.getOperand(), type);
    if (!object) {
        return nullptr;
    }
    if (mayBeNull) {
        emitRuntimeCheck(Builder.CreateIsNull(object), "Cast of null to class '" + targetName + "'");
    }
    if (downcast) {
        // Fails with the class the object has, from its vtable.
        llvm::Value* isInstance = Builder.CreateCall(getInstanceOfFunction(), {object, target->vtable}, "instanceof");
        llvm::BasicBlock* failBlock = llvm::BasicBlock::Create(TheContext, "cast.fail", CurrentFunction);
        llvm::BasicBlock* okBlock = llvm::BasicBlock::Create(TheContext, "cast.ok", CurrentFunction);
        Builder.CreateCondBr(isInstance, okBlock, failBlock);

        Builder.SetInsertPoint(failBlock);
        llvm::Value* actual = Builder.CreateLoad(Builder.getPtrTy(),
                                                 Builder.CreateConstInBoundsGEP1_32(Builder.getPtrTy(), loadVtable(object), NameSlot));
        llvm::Value* message = Builder.CreateCall(getStrConcatFunction(), {createStrLiteral("Cast of an object of class '"), actual});
        message = Builder.CreateCall(getStrConcatFunction(), {message, createStrLiteral("' to class '" + targetName + "'")});
        Builder.CreateCall(getOrCreatePanicFunction(), {strBytes(Builder, message)});
        Builder.CreateUnreachable();

        Builder.SetInsertPoint(okBlock);
    }
    return object;
}

// `(T) operand` for an operand of a nullable primitive type U?: aborts if it
// is null, and otherwise casts its value from U to T (nothing for T = U).
llvm::Value* CodeGenerator::codegenNullablePrimitiveCast(CastExprAST& node, const ValueType& type,
                                                         PrimitiveTypeAST::PrimitiveKind targetKind) {
    llvm::Value* nullable = codegenNullableValue(*node.getOperand(), type);
    if (!nullable) {
        return nullptr;
    }
    emitRuntimeCheck(Builder.CreateNot(isPresent(nullable, type)), "Cast of null to " + getPrimitiveTypeName(targetKind));
    return createCheckedCast(unwrapNullable(nullable, type), type.kind, targetKind);
}
