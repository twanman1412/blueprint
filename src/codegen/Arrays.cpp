// Arrays. An array is an object, reference-counted like any other: `T[]` is a
// final class of its own, made the first time a type names it (see
// arrayClassOf), that extends Object. Its objects are the object header, the
// public field `length` (a u32 that can't be assigned), and then the
// elements. So arrays are stored, passed, returned, nullable (`T[]?`) and
// type arguments like objects are, and `T[]` is only a `U[]` when T is U:
// arrays are invariant.

#include <functional>

#include "CodeGenerator.hpp"
#include "ConstantExpression.hpp"

namespace {

// The place of `length` and of the elements in an array object.
constexpr unsigned LengthIndex = 3;
constexpr unsigned ElementsIndex = 4;

} // namespace

// The class `T[]` for the element type `elementType`, made the first time it
// is needed; null if `elementType` names no type an element can have.
const CodeGenerator::ClassInfo* CodeGenerator::arrayClassOf(const TypeAST& elementType) {
    const std::string name = spellType(elementType) + "[]";
    if (auto known = Classes.find(name); known != Classes.end()) {
        return &known->second;
    }
    const ValueType element = valueTypeOf(&elementType);
    const auto* nullable = dynamic_cast<const NullableTypeAST*>(&elementType);
    const PrimitiveTypeAST* primitive = getPrimitiveType(nullable ? nullable->getInner() : &elementType);
    if (primitive ? primitive->getKind() == PrimitiveTypeAST::VOID : !element.objectClass) {
        return nullptr; // an unknown class
    }

    const ClassInfo& object = Classes.at("Object");
    ClassInfo& info = Classes[name];
    info.name = name;
    info.superclass = &object;
    info.isFinal = true;
    info.element = element;
    ArrayElementTypes.push_back(cloneType(elementType));
    info.elementType = ArrayElementTypes.back().get();
    info.type = llvm::StructType::create(TheContext, {Builder.getPtrTy(), Builder.getInt64Ty(), Builder.getInt64Ty(),
                                                      Builder.getInt32Ty(), llvm::ArrayType::get(arrayElementLLVMType(element), 0)},
                                         "array." + name);
    ClassInfo::Field length;
    length.index = LengthIndex;
    length.kind = PrimitiveTypeAST::UINT32;
    length.access = Access::Public;
    length.owner = &info;
    info.fields["length"] = length;

    info.vtableFunctions = object.vtableFunctions;
    info.vtableFunctions[NameSlot] = llvm::cast<llvm::Constant>(createStrLiteral(name));
    info.vtableFunctions[SuperSlot] = object.vtable;
    if (element.objectClass) {
        codegenArrayClassFunctions(info);
        info.vtableFunctions[DropSlot] = info.drop;
        info.vtableFunctions[ChildrenSlot] = info.children;
    }
    createVtable(info);
    return &info;
}

// How an element of type `element` is stored.
llvm::Type* CodeGenerator::arrayElementLLVMType(const ValueType& element) {
    if (element.nullable) {
        return getNullableLLVMType(element);
    }
    return element.objectClass ? Builder.getPtrTy() : getLLVMType(element.kind);
}

// `T[].<drop>(this)`, which releases the objects in the elements, and
// `T[].<children>(this)`, which pushes them onto the cycle collector's stack
// (see codegenChildrenFunction), for an array of objects.
void CodeGenerator::codegenArrayClassFunctions(ClassInfo& info) {
    llvm::IRBuilderBase::InsertPointGuard insertPoint(Builder);
    auto* type = llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false);
    info.drop = llvm::Function::Create(type, llvm::Function::InternalLinkage, info.name + ".<drop>", TheModule.get());
    info.children = llvm::Function::Create(type, llvm::Function::InternalLinkage, info.name + ".<children>", TheModule.get());
    getPossibleRootFunction();
    llvm::Function* push = TheModule->getFunction("bp.cc.push");

    // Visits every element, the last first, like the fields of an object.
    auto forEachElement = [&](llvm::Function* function, const std::function<void(llvm::Value*)>& visit) {
        llvm::Value* array = function->getArg(0);
        array->setName("this");
        llvm::BasicBlock* entry = llvm::BasicBlock::Create(TheContext, "entry", function);
        llvm::BasicBlock* loop = llvm::BasicBlock::Create(TheContext, "element", function);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(TheContext, "done", function);
        Builder.SetInsertPoint(entry);
        llvm::Value* length = Builder.CreateZExt(Builder.CreateLoad(Builder.getInt32Ty(),
                                                                    Builder.CreateStructGEP(info.type, array, LengthIndex), "length"),
                                                 Builder.getInt64Ty());
        Builder.CreateCondBr(Builder.CreateICmpEQ(length, Builder.getInt64(0)), done, loop);
        Builder.SetInsertPoint(loop);
        llvm::PHINode* remaining = Builder.CreatePHI(Builder.getInt64Ty(), 2, "remaining");
        remaining->addIncoming(length, entry);
        llvm::Value* index = Builder.CreateSub(remaining, Builder.getInt64(1), "index");
        visit(arrayElementAddress(info, array, index));
        remaining->addIncoming(index, Builder.GetInsertBlock());
        Builder.CreateCondBr(Builder.CreateICmpEQ(index, Builder.getInt64(0)), done, loop);
        Builder.SetInsertPoint(done);
        Builder.CreateRetVoid();
    };
    forEachElement(info.drop, [&](llvm::Value* pointer) {
        llvm::Value* element = Builder.CreateLoad(Builder.getPtrTy(), pointer, "element");
        Builder.CreateStore(llvm::ConstantPointerNull::get(Builder.getPtrTy()), pointer);
        emitRelease(element);
    });
    forEachElement(info.children, [&](llvm::Value* pointer) {
        Builder.CreateCall(push, {Builder.CreateLoad(Builder.getPtrTy(), pointer, "element")});
    });
}

// A new array of class `array` with `length` (an i64 that fits a u32)
// elements, all zero bits: 0, false, null.
llvm::Value* CodeGenerator::allocateArray(const ClassInfo& array, llvm::Value* length) {
    llvm::Value* end = Builder.CreateGEP(array.type, llvm::ConstantPointerNull::get(Builder.getPtrTy()),
                                         {Builder.getInt64(0), Builder.getInt32(ElementsIndex), length}, "array.end");
    llvm::Value* size = Builder.CreatePtrToInt(end, Builder.getInt64Ty(), "array.size");
    llvm::Value* object = Builder.CreateCall(getMallocFunction(), {size}, "new.array");
    emitRuntimeCheck(Builder.CreateIsNull(object), "Out of memory for a new " + array.name);
    Builder.CreateMemSet(object, Builder.getInt8(0), size, llvm::MaybeAlign(8));
    initializeObjectHeader(array, object);
    Builder.CreateStore(Builder.CreateTrunc(length, Builder.getInt32Ty()), Builder.CreateStructGEP(array.type, object, LengthIndex));
    return object;
}

// Generates `value` for an element of type `element`: an object is a
// reference of its own, which storeElement takes over.
llvm::Value* CodeGenerator::codegenElementValue(ExprAST& value, const ValueType& element) {
    if (element.nullable) {
        return codegenNullableValue(value, element);
    }
    if (element.objectClass) {
        return codegenObjectValue(value, *element.objectClass);
    }
    llvm::Value* generated = codegenWithExpectedType(value, element.kind);
    return generated ? convertImplicitly(generated, element.kind) : nullptr;
}

// Stores `value`, from codegenElementValue, at `pointer`, releasing the
// object the element held.
void CodeGenerator::storeElement(llvm::Value* pointer, llvm::Value* value, const ValueType& element) {
    if (element.objectClass) {
        storeObject(pointer, value);
    } else {
        Builder.CreateStore(value, pointer);
    }
}

// The address of element `index` (an i64) of `object`, an array of class
// `array`, without a bounds check.
llvm::Value* CodeGenerator::arrayElementAddress(const ClassInfo& array, llvm::Value* object, llvm::Value* index) {
    return Builder.CreateGEP(array.type, object, {Builder.getInt64(0), Builder.getInt32(ElementsIndex), index}, "element.ptr");
}

// The address of element `index` (an i64) of `object`, an array of class
// `array`; an index past the end (or a negative one, which is too large as
// an unsigned number) aborts.
llvm::Value* CodeGenerator::arrayElementPointer(const ClassInfo& array, llvm::Value* object, llvm::Value* index) {
    llvm::Value* length = Builder.CreateLoad(Builder.getInt32Ty(), Builder.CreateStructGEP(array.type, object, LengthIndex), "length");
    emitRuntimeCheck(Builder.CreateICmpUGE(index, Builder.CreateZExt(length, Builder.getInt64Ty())), "Array index out of bounds");
    return arrayElementAddress(array, object, index);
}

// The class of `operand` if it is an array, or null. Generates no code.
const CodeGenerator::ClassInfo* CodeGenerator::arrayClassOfExpr(ExprAST& operand) {
    if (dynamic_cast<SuperExprAST*>(&operand)) {
        return nullptr;
    }
    const ClassInfo* array = objectClassOf(operand);
    return array && array->isArray() ? array : nullptr;
}

// Generates the array `operand` of class `array` and the element `index` of
// it: the address of the element, the array, and whether the array is a
// reference of its own that the caller releases when done with the element.
llvm::Value* CodeGenerator::codegenElementPointer(ExprAST& operand, ExprAST& index, const ClassInfo& array, llvm::Value*& object,
                                                  bool& owned) {
    object = codegenObjectOperand(operand, array, owned);
    if (!object) {
        return nullptr;
    }
    llvm::Value* position = index.codegen(*this);
    if (!position || !isIntegerPrimitiveKind(inferPrimitiveKind(position))) {
        if (owned) {
            emitRelease(object);
        }
        return position ? logError("An array index must be an integer") : nullptr;
    }
    return arrayElementPointer(array, object, castValueToType(position, Builder.getInt64Ty()));
}

// The type of the element `node` names, if it is an element of an array.
std::optional<CodeGenerator::ValueType> CodeGenerator::elementTypeOf(IndexExprAST& node) {
    const ClassInfo* array = arrayClassOfExpr(*node.getOperand());
    return array ? array->element : std::nullopt;
}

// `new T[n]` and `new T[n](value)`, of class `array`: `n` elements holding
// the fill value, evaluated once (the same reference, for an object), or
// else T's zero value: 0, false, '\0', 0/1, "" or null. Other types have no
// zero value, so need a fill value.
llvm::Value* CodeGenerator::codegenArrayNew(ArrayNewExprAST& node, const ClassInfo& array) {
    const ValueType& element = *array.element;
    if (!node.getFill() && element.objectClass && !element.nullable) {
        return logError(("Class '" + element.objectClass->name + "' has no zero value, so new " + array.name.substr(0, array.name.size() - 2)
                         + "[n] needs a fill value: write new " + element.objectClass->name + "[n](value), or use an array of "
                         + element.objectClass->name + "?").c_str());
    }

    llvm::Value* length = nullptr;
    const ConstantResult constant = evaluateConstantExpression(*node.getSize());
    if (constant.state == ConstantResult::Error) {
        return logError(constant.error.c_str());
    }
    if (constant.state == ConstantResult::Value) {
        std::string whyNot;
        if (!constantFitsKind(constant.value, PrimitiveTypeAST::UINT32, false, &whyNot)) {
            return logError(("Invalid array size: " + whyNot).c_str());
        }
        length = Builder.getInt64(constant.value.value.numerator.getZExtValue());
    } else {
        llvm::Value* size = node.getSize()->codegen(*this);
        if (!size) {
            return nullptr;
        }
        if (!isIntegerPrimitiveKind(inferPrimitiveKind(size))) {
            return logError("An array size must be an integer");
        }
        length = castValueToType(size, Builder.getInt64Ty()); // a negative size becomes too large
        emitRuntimeCheck(Builder.CreateICmpUGT(length, Builder.getInt64(UINT32_MAX)), "Array size out of range: it must fit a u32");
    }

    llvm::Value* fill = nullptr;
    if (node.getFill()) {
        if (!(fill = codegenElementValue(*node.getFill(), element))) {
            return nullptr;
        }
    } else if (!element.nullable && !element.objectClass
               && (element.kind == PrimitiveTypeAST::STR || isFractionalPrimitiveKind(element.kind))) {
        fill = getZeroValue(element.kind); // "" or 0/1, not zero bits
    }

    llvm::Value* object = allocateArray(array, length);
    if (fill) {
        llvm::BasicBlock* before = Builder.GetInsertBlock();
        llvm::BasicBlock* loop = llvm::BasicBlock::Create(TheContext, "array.fill", before->getParent());
        llvm::BasicBlock* done = llvm::BasicBlock::Create(TheContext, "array.fill.end", before->getParent());
        Builder.CreateCondBr(Builder.CreateICmpEQ(length, Builder.getInt64(0)), done, loop);
        Builder.SetInsertPoint(loop);
        llvm::PHINode* index = Builder.CreatePHI(Builder.getInt64Ty(), 2, "array.fill.i");
        index->addIncoming(Builder.getInt64(0), before);
        Builder.CreateStore(fill, arrayElementAddress(array, object, index));
        if (element.objectClass) {
            emitRetain(fill); // each element holds a reference
        }
        llvm::Value* next = Builder.CreateAdd(index, Builder.getInt64(1), "array.fill.next");
        index->addIncoming(next, loop);
        Builder.CreateCondBr(Builder.CreateICmpEQ(next, length), done, loop);
        Builder.SetInsertPoint(done);
        if (element.objectClass) {
            emitRelease(fill); // the fill value's own reference
        }
    }
    return object;
}

// `{a, b, c}` for an array of class `array`.
llvm::Value* CodeGenerator::codegenArrayLiteral(ArrayLiteralExprAST& node, const ClassInfo& array) {
    const ValueType& element = *array.element;
    llvm::Value* object = allocateArray(array, Builder.getInt64(node.getElements().size()));
    for (size_t i = 0; i < node.getElements().size(); ++i) {
        llvm::Value* value = codegenElementValue(*node.getElements()[i], element);
        if (!value) {
            return nullptr;
        }
        storeElement(arrayElementAddress(array, object, Builder.getInt64(i)),
                     value, element);
    }
    return object;
}

llvm::Value* CodeGenerator::visit(ArrayLiteralExprAST& node) {
    return logError("An array literal needs a known array type: use it where an array is expected, as for a variable, field, "
                    "parameter or result of an array type");
}

llvm::Value* CodeGenerator::visit(ArrayNewExprAST& node) {
    const ClassInfo* array = arrayClassOf(*node.getElementType());
    if (!array) {
        return logError(("Unknown type '" + spellType(*node.getElementType()) + "' in a new array").c_str());
    }
    return reportObjectValue("'new " + array->name.substr(0, array->name.size() - 2) + "[n]'", *array);
}

// `e[index]`: an element of an array, or a character of a str (counting
// characters, not bytes); past the end aborts. An element that holds an
// object, or may be null, is generated by codegenObjectValue or
// codegenRawNullable.
llvm::Value* CodeGenerator::visit(IndexExprAST& node) {
    if (const ClassInfo* array = arrayClassOfExpr(*node.getOperand())) {
        const ValueType& element = *array->element;
        if (element.nullable) {
            return logError(mayBeNull("An element of " + array->name).c_str());
        }
        if (element.objectClass) {
            return reportObjectValue("An element of " + array->name, *element.objectClass);
        }
        llvm::Value* object = nullptr;
        bool owned = false;
        llvm::Value* pointer = codegenElementPointer(*node.getOperand(), *node.getIndex(), *array, object, owned);
        if (!pointer) {
            return nullptr;
        }
        llvm::Value* value = Builder.CreateLoad(arrayElementLLVMType(element), pointer, "element");
        setValuePrimitiveKind(value, element.kind);
        if (owned) {
            emitRelease(object);
        }
        return value;
    }

    llvm::Value* str = node.getOperand()->codegen(*this);
    if (!str) {
        return nullptr;
    }
    PrimitiveTypeAST::PrimitiveKind strKind;
    if (!getValuePrimitiveKind(str, strKind) || strKind != PrimitiveTypeAST::STR) {
        return logError("Only an array or a str can be indexed");
    }
    llvm::Value* index = node.getIndex()->codegen(*this);
    if (!index) {
        return nullptr;
    }
    if (!isIntegerPrimitiveKind(inferPrimitiveKind(index))) {
        return logError("A str index must be an integer");
    }
    index = castValueToType(index, Builder.getInt64Ty()); // a negative index becomes too large
    llvm::Value* character = Builder.CreateCall(getStrCharAtFunction(), {str, index}, "str.char");
    setValuePrimitiveKind(character, PrimitiveTypeAST::CHAR);
    return character;
}

// Generates the element `node`, of type `type` (an object or a T?): a
// reference of its own for an object.
llvm::Value* CodeGenerator::codegenElement(IndexExprAST& node, const ValueType& type) {
    const ClassInfo* array = arrayClassOfExpr(*node.getOperand());
    llvm::Value* object = nullptr;
    bool owned = false;
    llvm::Value* pointer = codegenElementPointer(*node.getOperand(), *node.getIndex(), *array, object, owned);
    if (!pointer) {
        return nullptr;
    }
    llvm::Value* value = Builder.CreateLoad(arrayElementLLVMType(type), pointer, "element");
    if (type.objectClass) {
        emitRetain(value); // before the array goes, which may release the element
    }
    if (owned) {
        emitRelease(object);
    }
    return value;
}

// `e[index] = value;`: stores into an element of an array. A str's
// characters can't be assigned.
llvm::Value* CodeGenerator::visit(IndexAssignStmtAST& node) {
    const ClassInfo* array = arrayClassOfExpr(*node.getOperand());
    if (!array) {
        const std::optional<PrimitiveTypeAST::PrimitiveKind> kind = staticPrimitiveKind(*node.getOperand());
        return logError(kind && *kind == PrimitiveTypeAST::STR ? "A str is immutable: its characters can't be assigned"
                                                              : "Only an element of an array can be assigned with '[index]'");
    }
    llvm::Value* object = nullptr;
    bool owned = false;
    llvm::Value* pointer = codegenElementPointer(*node.getOperand(), *node.getIndex(), *array, object, owned);
    if (!pointer) {
        return nullptr;
    }
    llvm::Value* value = codegenElementValue(*node.getValue(), *array->element);
    if (!value) {
        return nullptr;
    }
    storeElement(pointer, value, *array->element);
    if (owned) {
        emitRelease(object);
    }
    return value;
}
