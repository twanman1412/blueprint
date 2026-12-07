#include <llvm/IR/Constants.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/raw_ostream.h>
#include <cstdio>
#include <algorithm>
#include <set>
#include <string>
#include <utility>

#include "CodeGenerator.hpp"
#include "ConstantExpression.hpp"
#include "../ast/exprAST.hpp"
#include "../ast/stmtAST.hpp"
#include "../ast/commonAST.hpp"

namespace {

std::optional<uint64_t> getStaticIntegerIndex(const ExprAST* expr) {
    if (const auto* integerExpr = dynamic_cast<const IntegerExprAST*>(expr)) {
        return integerExpr->getValue();
    }
    return std::nullopt;
}

// Pushes a value on a stack for the lifetime of the guard, so every early
// return pops it again.
template <typename T>
class ScopedPush {
public:
    ScopedPush(std::vector<T>& stack, T value) : stack(stack) { stack.push_back(std::move(value)); }
    ~ScopedPush() { stack.pop_back(); }
    ScopedPush(const ScopedPush&) = delete;
    ScopedPush& operator=(const ScopedPush&) = delete;

private:
    std::vector<T>& stack;
};

bool isIntegerPrimitiveKind(PrimitiveTypeAST::PrimitiveKind kind) {
    switch (kind) {
        case PrimitiveTypeAST::INT8:
        case PrimitiveTypeAST::INT16:
        case PrimitiveTypeAST::INT32:
        case PrimitiveTypeAST::INT64:
        case PrimitiveTypeAST::UINT8:
        case PrimitiveTypeAST::UINT16:
        case PrimitiveTypeAST::UINT32:
        case PrimitiveTypeAST::UINT64:
            return true;
        default:
            return false;
    }
}

unsigned getIntegerBitWidth(PrimitiveTypeAST::PrimitiveKind kind) {
    switch (kind) {
        case PrimitiveTypeAST::INT8:
        case PrimitiveTypeAST::UINT8: return 8;
        case PrimitiveTypeAST::INT16:
        case PrimitiveTypeAST::UINT16: return 16;
        case PrimitiveTypeAST::INT32:
        case PrimitiveTypeAST::UINT32: return 32;
        default: return 64;
    }
}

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

const char* getBinaryOperatorSymbol(int op) {
    switch (op) {
        case BinaryExprAST::PLUS: return "+";
        case BinaryExprAST::MINUS: return "-";
        case BinaryExprAST::MULTIPLY: return "*";
        case BinaryExprAST::DIVIDE: return "/";
        case BinaryExprAST::MODULO: return "%";
        case BinaryExprAST::EQUAL: return "==";
        case BinaryExprAST::NOT_EQUAL: return "!=";
        case BinaryExprAST::LESS_THAN: return "<";
        case BinaryExprAST::LESS_EQUAL: return "<=";
        case BinaryExprAST::GREATER_THAN: return ">";
        case BinaryExprAST::GREATER_EQUAL: return ">=";
        case BinaryExprAST::LOGICAL_AND: return "&&";
        case BinaryExprAST::LOGICAL_OR: return "||";
        case BinaryExprAST::BIT_AND: return "&";
        case BinaryExprAST::BIT_OR: return "|";
        case BinaryExprAST::BIT_XOR: return "^";
        case BinaryExprAST::SHIFT_LEFT: return "<<";
        case BinaryExprAST::SHIFT_RIGHT: return ">>";
    }
    return "?";
}

bool isFloatPrimitiveKind(PrimitiveTypeAST::PrimitiveKind kind) {
    return kind == PrimitiveTypeAST::FLOAT32 || kind == PrimitiveTypeAST::FLOAT64;
}

}

class CodeGenerator::VariableScopeGuard {
public:
    explicit VariableScopeGuard(CodeGenerator& generator)
        : generator(generator),
          namedValues(generator.NamedValues),
          namedPrimitiveKinds(generator.NamedPrimitiveKinds),
          namedArrayElementKinds(generator.NamedArrayElementKinds),
          namedArrayTypes(generator.NamedArrayTypes) {}

    ~VariableScopeGuard() {
        generator.NamedValues = std::move(namedValues);
        generator.NamedPrimitiveKinds = std::move(namedPrimitiveKinds);
        generator.NamedArrayElementKinds = std::move(namedArrayElementKinds);
        generator.NamedArrayTypes = std::move(namedArrayTypes);
    }

    VariableScopeGuard(const VariableScopeGuard&) = delete;
    VariableScopeGuard& operator=(const VariableScopeGuard&) = delete;

private:
    CodeGenerator& generator;
    std::map<std::string, llvm::AllocaInst*> namedValues;
    std::map<std::string, PrimitiveTypeAST::PrimitiveKind> namedPrimitiveKinds;
    std::map<std::string, PrimitiveTypeAST::PrimitiveKind> namedArrayElementKinds;
    std::map<std::string, llvm::ArrayType*> namedArrayTypes;
};

CodeGenerator::CodeGenerator()
    : TheContext(), Builder(TheContext), TheModule(nullptr), NamedValues(), NamedPrimitiveKinds(), ValuePrimitiveKinds(), CurrentFunction(nullptr), CurrentClassName(), CurrentClassIsApplication(false) {
    TheModule = std::make_unique<llvm::Module>("BluePrint", TheContext);
}

llvm::Value* CodeGenerator::logError(const char* str) {
    fprintf(stderr, "CodeGen Error: %s\n", str);
    return nullptr;
}

void CodeGenerator::dumpIR() const {
    TheModule->print(llvm::outs(), nullptr);
}

std::unique_ptr<llvm::Module> CodeGenerator::takeModule() {
    return std::move(TheModule);
}

bool CodeGenerator::isCurrentBlockTerminated() const {
    const llvm::BasicBlock* block = Builder.GetInsertBlock();
    return block && block->getTerminatorOrNull() != nullptr;
}

void CodeGenerator::setNamedValue(const std::string& name, llvm::AllocaInst* value) {
    NamedValues[name] = value;
}

void CodeGenerator::setNamedPrimitiveKind(const std::string& name, PrimitiveTypeAST::PrimitiveKind kind) {
    NamedPrimitiveKinds[name] = kind;
}

bool CodeGenerator::getNamedPrimitiveKind(const std::string& name, PrimitiveTypeAST::PrimitiveKind& outKind) const {
    auto it = NamedPrimitiveKinds.find(name);
    if (it == NamedPrimitiveKinds.end()) {
        return false;
    }

    outKind = it->second;
    return true;
}

void CodeGenerator::setValuePrimitiveKind(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind kind) {
    if (value) {
        ValuePrimitiveKinds[value] = kind;
    }
}

bool CodeGenerator::getValuePrimitiveKind(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind& outKind) const {
    if (!value) {
        return false;
    }

    auto it = ValuePrimitiveKinds.find(value);
    if (it == ValuePrimitiveKinds.end()) {
        return false;
    }

    outKind = it->second;
    return true;
}

const PrimitiveTypeAST* CodeGenerator::getPrimitiveType(const TypeAST* typeAST) const {
    return dynamic_cast<const PrimitiveTypeAST*>(typeAST);
}

bool CodeGenerator::isUnsignedPrimitiveKind(PrimitiveTypeAST::PrimitiveKind kind) const {
    return kind == PrimitiveTypeAST::UINT8 || kind == PrimitiveTypeAST::UINT16 || kind == PrimitiveTypeAST::UINT32 || kind == PrimitiveTypeAST::UINT64;
}

bool CodeGenerator::isFractionalPrimitiveKind(PrimitiveTypeAST::PrimitiveKind kind) const {
    return kind == PrimitiveTypeAST::FRACTIONAL32 || kind == PrimitiveTypeAST::FRACTIONAL64;
}

bool CodeGenerator::isFractionalValue(llvm::Value* value) const {
    PrimitiveTypeAST::PrimitiveKind kind;
    return getValuePrimitiveKind(value, kind) && isFractionalPrimitiveKind(kind);
}

unsigned CodeGenerator::getFractionalComponentBitWidth(PrimitiveTypeAST::PrimitiveKind kind) const {
    switch (kind) {
        case PrimitiveTypeAST::FRACTIONAL32:
            return 16;
        case PrimitiveTypeAST::FRACTIONAL64:
            return 32;
        default:
            return 32;
    }
}

PrimitiveTypeAST::PrimitiveKind CodeGenerator::getFractionalPrimitiveKindForType(llvm::Type* type) const {
    if (!type || !type->isStructTy()) {
        return PrimitiveTypeAST::INT32;
    }

    auto* structType = llvm::dyn_cast<llvm::StructType>(type);
    if (!structType || structType->getNumElements() != 2) {
        return PrimitiveTypeAST::INT32;
    }

    llvm::Type* numeratorType = structType->getElementType(0);
    llvm::Type* denominatorType = structType->getElementType(1);
    if (!numeratorType->isIntegerTy() || !denominatorType->isIntegerTy()) {
        return PrimitiveTypeAST::INT32;
    }

    if (numeratorType->getIntegerBitWidth() == 16 && denominatorType->getIntegerBitWidth() == 16) {
        return PrimitiveTypeAST::FRACTIONAL32;
    }

    if (numeratorType->getIntegerBitWidth() == 32 && denominatorType->getIntegerBitWidth() == 32) {
        return PrimitiveTypeAST::FRACTIONAL64;
    }

    return PrimitiveTypeAST::INT32;
}

llvm::Type* CodeGenerator::getFractionalComponentType(PrimitiveTypeAST::PrimitiveKind kind) {
    return llvm::Type::getIntNTy(TheContext, getFractionalComponentBitWidth(kind));
}

llvm::StructType* CodeGenerator::getFractionalLLVMType(PrimitiveTypeAST::PrimitiveKind kind) {
    llvm::Type* componentType = getFractionalComponentType(kind);
    return llvm::StructType::get(TheContext, {componentType, componentType});
}

llvm::Function* CodeGenerator::getOrCreateGcdFunction(unsigned bitWidth) {
    const std::string name = "__blueprint_gcd_i" + std::to_string(bitWidth);
    if (llvm::Function* existing = TheModule->getFunction(name)) {
        return existing;
    }

    llvm::Type* intTy = llvm::Type::getIntNTy(TheContext, bitWidth);
    llvm::FunctionType* funcTy = llvm::FunctionType::get(intTy, {intTy, intTy}, false);
    llvm::Function* gcdFunc = llvm::Function::Create(
        funcTy, llvm::Function::InternalLinkage, name, TheModule.get());
    gcdFunc->addFnAttr(llvm::Attribute::NoUnwind);

    llvm::Value* argA = gcdFunc->getArg(0);
    llvm::Value* argB = gcdFunc->getArg(1);
    argA->setName("a");
    argB->setName("b");

    llvm::BasicBlock* entryBB  = llvm::BasicBlock::Create(TheContext, "entry",  gcdFunc);
    llvm::BasicBlock* loopBB   = llvm::BasicBlock::Create(TheContext, "loop",   gcdFunc);
    llvm::BasicBlock* bodyBB   = llvm::BasicBlock::Create(TheContext, "body",   gcdFunc);
    llvm::BasicBlock* returnBB = llvm::BasicBlock::Create(TheContext, "return", gcdFunc);

    // entry: take absolute values so negative numerators don't break GCD
    llvm::IRBuilder<> b(entryBB);
    llvm::Value* zero = llvm::ConstantInt::get(intTy, 0, true);
    llvm::Value* absA = b.CreateSelect(b.CreateICmpSLT(argA, zero), b.CreateNeg(argA, "neg.a"), argA, "abs.a");
    llvm::Value* absB = b.CreateSelect(b.CreateICmpSLT(argB, zero), b.CreateNeg(argB, "neg.b"), argB, "abs.b");
    b.CreateBr(loopBB);

    // loop header: phi nodes for (a, b)
    b.SetInsertPoint(loopBB);
    llvm::PHINode* phiA = b.CreatePHI(intTy, 2, "phi.a");
    llvm::PHINode* phiB = b.CreatePHI(intTy, 2, "phi.b");
    phiA->addIncoming(absA, entryBB);
    phiB->addIncoming(absB, entryBB);
    llvm::Value* bIsZero = b.CreateICmpEQ(phiB, zero, "b.is.zero");
    b.CreateCondBr(bIsZero, returnBB, bodyBB);

    // body: a = b, b = a % b  (Euclidean step)
    b.SetInsertPoint(bodyBB);
    llvm::Value* rem = b.CreateSRem(phiA, phiB, "rem");
    phiA->addIncoming(phiB, bodyBB);
    phiB->addIncoming(rem,  bodyBB);
    b.CreateBr(loopBB);

    // return: when b == 0, a holds the GCD; guard against gcd==0 (both inputs were 0)
    b.SetInsertPoint(returnBB);
    llvm::Value* one = llvm::ConstantInt::get(intTy, 1, true);
    llvm::Value* gcdIsZero = b.CreateICmpEQ(phiA, zero, "gcd.is.zero");
    llvm::Value* safeGcd = b.CreateSelect(gcdIsZero, one, phiA, "safe.gcd");
    b.CreateRet(safeGcd);

    return gcdFunc;
}

llvm::Value* CodeGenerator::buildFractionValue(llvm::Value* numerator, llvm::Value* denominator, PrimitiveTypeAST::PrimitiveKind kind) {
    if (!numerator || !denominator || !isFractionalPrimitiveKind(kind)) {
        return nullptr;
    }

    llvm::Type* componentType = getFractionalComponentType(kind);
    numerator = castValueToType(numerator, componentType);
    denominator = castValueToType(denominator, componentType);
    if (!numerator || !denominator) {
        return nullptr;
    }

    const unsigned bitWidth = getFractionalComponentBitWidth(kind);
    llvm::Type* intTy = componentType;
    llvm::Value* zero = llvm::ConstantInt::get(intTy, 0, true);
    llvm::Value* one  = llvm::ConstantInt::get(intTy, 1, true);
    llvm::Value* negOne = llvm::ConstantInt::get(intTy, -1, true);

    // Sign-normalise: denominator is always positive.
    // If den < 0 flip both signs; if den == 0 force den = 1 (degenerate guard).
    llvm::Value* denIsNeg  = Builder.CreateICmpSLT(denominator, zero, "den.is.neg");
    llvm::Value* denIsZero = Builder.CreateICmpEQ(denominator, zero, "den.is.zero");
    llvm::Value* signFlip  = Builder.CreateSelect(denIsNeg, negOne, one, "sign.flip");
    numerator   = Builder.CreateMul(numerator,   signFlip, "fr.sign.num");
    denominator = Builder.CreateMul(denominator, signFlip, "fr.sign.den");
    denominator = Builder.CreateSelect(denIsZero, one, denominator, "fr.den.safe");

    // GCD reduction
    llvm::Function* gcdFunc = getOrCreateGcdFunction(bitWidth);
    llvm::Value* gcd = Builder.CreateCall(gcdFunc, {numerator, denominator}, "fr.gcd");
    numerator   = Builder.CreateSDiv(numerator,   gcd, "fr.red.num");
    denominator = Builder.CreateSDiv(denominator, gcd, "fr.red.den");

    llvm::StructType* fractionType = getFractionalLLVMType(kind);
    llvm::Value* result = llvm::UndefValue::get(fractionType);
    result = Builder.CreateInsertValue(result, numerator,   {0}, "fr.set.num");
    result = Builder.CreateInsertValue(result, denominator, {1}, "fr.set.den");
    setValuePrimitiveKind(result, kind);
    return result;
}

bool CodeGenerator::decomposeFractionValue(llvm::Value* fractionValue, PrimitiveTypeAST::PrimitiveKind kind, llvm::Value*& numerator, llvm::Value*& denominator) {
    if (!fractionValue || !isFractionalPrimitiveKind(kind)) {
        return false;
    }

    if (!fractionValue->getType()->isStructTy()) {
        return false;
    }

    numerator = Builder.CreateExtractValue(fractionValue, {0}, "fr.num");
    denominator = Builder.CreateExtractValue(fractionValue, {1}, "fr.den");
    return numerator && denominator;
}

llvm::Value* CodeGenerator::castIntegerToFraction(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind targetKind) {
    if (!value || !value->getType()->isIntegerTy() || !isFractionalPrimitiveKind(targetKind)) {
        return nullptr;
    }

    llvm::Type* componentType = getFractionalComponentType(targetKind);
    llvm::Value* numerator = castValueToType(value, componentType);
    if (!numerator) {
        return nullptr;
    }

    llvm::Value* denominator = llvm::ConstantInt::get(componentType, 1, true);
    return buildFractionValue(numerator, denominator, targetKind);
}

llvm::Value* CodeGenerator::castFractionToFloatingPoint(llvm::Value* value, llvm::Type* targetType) {
    if (!value || !targetType || !targetType->isFloatingPointTy()) {
        return nullptr;
    }

    PrimitiveTypeAST::PrimitiveKind kind;
    if (!getValuePrimitiveKind(value, kind) || !isFractionalPrimitiveKind(kind)) {
        return nullptr;
    }

    llvm::Value* numerator = nullptr;
    llvm::Value* denominator = nullptr;
    if (!decomposeFractionValue(value, kind, numerator, denominator)) {
        return nullptr;
    }

    llvm::Value* numeratorFloat = castValueToType(numerator, targetType);
    llvm::Value* denominatorFloat = castValueToType(denominator, targetType);
    if (!numeratorFloat || !denominatorFloat) {
        return nullptr;
    }

    return Builder.CreateFDiv(numeratorFloat, denominatorFloat, "fr.tofp");
}

llvm::Value* CodeGenerator::createFractionArithmetic(int op, llvm::Value* leftValue, llvm::Value* rightValue) {
    if (!leftValue || !rightValue) {
        return nullptr;
    }

    PrimitiveTypeAST::PrimitiveKind leftKind;
    PrimitiveTypeAST::PrimitiveKind rightKind;
    const bool leftHasKind = getValuePrimitiveKind(leftValue, leftKind);
    const bool rightHasKind = getValuePrimitiveKind(rightValue, rightKind);

    PrimitiveTypeAST::PrimitiveKind targetKind = PrimitiveTypeAST::FRACTIONAL32;
    if (leftHasKind && leftKind == PrimitiveTypeAST::FRACTIONAL64) {
        targetKind = PrimitiveTypeAST::FRACTIONAL64;
    }
    if (rightHasKind && rightKind == PrimitiveTypeAST::FRACTIONAL64) {
        targetKind = PrimitiveTypeAST::FRACTIONAL64;
    }

    if (!leftHasKind || !isFractionalPrimitiveKind(leftKind)) {
        leftValue = castIntegerToFraction(leftValue, targetKind);
    } else {
        leftValue = castValueToType(leftValue, getFractionalLLVMType(targetKind));
    }

    if (!rightHasKind || !isFractionalPrimitiveKind(rightKind)) {
        rightValue = castIntegerToFraction(rightValue, targetKind);
    } else {
        rightValue = castValueToType(rightValue, getFractionalLLVMType(targetKind));
    }

    if (!leftValue || !rightValue) {
        return nullptr;
    }

    llvm::Value* leftNumerator = nullptr;
    llvm::Value* leftDenominator = nullptr;
    llvm::Value* rightNumerator = nullptr;
    llvm::Value* rightDenominator = nullptr;
    if (!decomposeFractionValue(leftValue, targetKind, leftNumerator, leftDenominator) ||
        !decomposeFractionValue(rightValue, targetKind, rightNumerator, rightDenominator)) {
        return nullptr;
    }

    const unsigned componentBits = getFractionalComponentBitWidth(targetKind);
    llvm::Type* calcType = llvm::Type::getIntNTy(TheContext, componentBits * 2);

    leftNumerator = castValueToType(leftNumerator, calcType);
    leftDenominator = castValueToType(leftDenominator, calcType);
    rightNumerator = castValueToType(rightNumerator, calcType);
    rightDenominator = castValueToType(rightDenominator, calcType);
    if (!leftNumerator || !leftDenominator || !rightNumerator || !rightDenominator) {
        return nullptr;
    }

    llvm::Value* resultNumerator = nullptr;
    llvm::Value* resultDenominator = nullptr;

    switch (op) {
        case BinaryExprAST::PLUS:
            resultNumerator = Builder.CreateAdd(
                Builder.CreateMul(leftNumerator, rightDenominator, "fr.ln_rd"),
                Builder.CreateMul(rightNumerator, leftDenominator, "fr.rn_ld"),
                "fr.add.num"
            );
            resultDenominator = Builder.CreateMul(leftDenominator, rightDenominator, "fr.add.den");
            break;
        case BinaryExprAST::MINUS:
            resultNumerator = Builder.CreateSub(
                Builder.CreateMul(leftNumerator, rightDenominator, "fr.ln_rd"),
                Builder.CreateMul(rightNumerator, leftDenominator, "fr.rn_ld"),
                "fr.sub.num"
            );
            resultDenominator = Builder.CreateMul(leftDenominator, rightDenominator, "fr.sub.den");
            break;
        case BinaryExprAST::MULTIPLY:
            resultNumerator = Builder.CreateMul(leftNumerator, rightNumerator, "fr.mul.num");
            resultDenominator = Builder.CreateMul(leftDenominator, rightDenominator, "fr.mul.den");
            break;
        case BinaryExprAST::DIVIDE:
            resultNumerator = Builder.CreateMul(leftNumerator, rightDenominator, "fr.div.num");
            resultDenominator = Builder.CreateMul(leftDenominator, rightNumerator, "fr.div.den");
            break;
        default:
            return nullptr;
    }

    llvm::Type* componentType = getFractionalComponentType(targetKind);
    resultNumerator = castValueToType(resultNumerator, componentType);
    resultDenominator = castValueToType(resultDenominator, componentType);
    return buildFractionValue(resultNumerator, resultDenominator, targetKind);
}

llvm::Value* CodeGenerator::createFractionComparison(int op, llvm::Value* leftValue, llvm::Value* rightValue) {
    if (!leftValue || !rightValue) {
        return nullptr;
    }

    PrimitiveTypeAST::PrimitiveKind leftKind;
    PrimitiveTypeAST::PrimitiveKind rightKind;
    const bool leftHasKind = getValuePrimitiveKind(leftValue, leftKind);
    const bool rightHasKind = getValuePrimitiveKind(rightValue, rightKind);

    PrimitiveTypeAST::PrimitiveKind targetKind = PrimitiveTypeAST::FRACTIONAL32;
    if (leftHasKind && leftKind == PrimitiveTypeAST::FRACTIONAL64) {
        targetKind = PrimitiveTypeAST::FRACTIONAL64;
    }
    if (rightHasKind && rightKind == PrimitiveTypeAST::FRACTIONAL64) {
        targetKind = PrimitiveTypeAST::FRACTIONAL64;
    }

    if (!leftHasKind || !isFractionalPrimitiveKind(leftKind)) {
        leftValue = castIntegerToFraction(leftValue, targetKind);
    } else {
        leftValue = castValueToType(leftValue, getFractionalLLVMType(targetKind));
    }

    if (!rightHasKind || !isFractionalPrimitiveKind(rightKind)) {
        rightValue = castIntegerToFraction(rightValue, targetKind);
    } else {
        rightValue = castValueToType(rightValue, getFractionalLLVMType(targetKind));
    }

    if (!leftValue || !rightValue) {
        return nullptr;
    }

    llvm::Value* leftNumerator = nullptr;
    llvm::Value* leftDenominator = nullptr;
    llvm::Value* rightNumerator = nullptr;
    llvm::Value* rightDenominator = nullptr;
    if (!decomposeFractionValue(leftValue, targetKind, leftNumerator, leftDenominator) ||
        !decomposeFractionValue(rightValue, targetKind, rightNumerator, rightDenominator)) {
        return nullptr;
    }

    const unsigned componentBits = getFractionalComponentBitWidth(targetKind);
    llvm::Type* calcType = llvm::Type::getIntNTy(TheContext, componentBits * 2);

    leftNumerator = castValueToType(leftNumerator, calcType);
    leftDenominator = castValueToType(leftDenominator, calcType);
    rightNumerator = castValueToType(rightNumerator, calcType);
    rightDenominator = castValueToType(rightDenominator, calcType);

    llvm::Value* leftCross = Builder.CreateMul(leftNumerator, rightDenominator, "fr.cmp.left");
    llvm::Value* rightCross = Builder.CreateMul(rightNumerator, leftDenominator, "fr.cmp.right");

    switch (op) {
        case BinaryExprAST::LESS_THAN:
            return Builder.CreateICmpSLT(leftCross, rightCross, "fr.cmp");
        case BinaryExprAST::LESS_EQUAL:
            return Builder.CreateICmpSLE(leftCross, rightCross, "fr.cmp");
        case BinaryExprAST::GREATER_THAN:
            return Builder.CreateICmpSGT(leftCross, rightCross, "fr.cmp");
        case BinaryExprAST::GREATER_EQUAL:
            return Builder.CreateICmpSGE(leftCross, rightCross, "fr.cmp");
        case BinaryExprAST::EQUAL:
            return Builder.CreateICmpEQ(leftCross, rightCross, "fr.cmp");
        case BinaryExprAST::NOT_EQUAL:
            return Builder.CreateICmpNE(leftCross, rightCross, "fr.cmp");
        default:
            return nullptr;
    }
}

bool CodeGenerator::isUnsignedValue(llvm::Value* value) const {
    PrimitiveTypeAST::PrimitiveKind kind;
    return getValuePrimitiveKind(value, kind) && isUnsignedPrimitiveKind(kind);
}

PrimitiveTypeAST::PrimitiveKind CodeGenerator::getIntegerPrimitiveKind(unsigned bitWidth, bool isUnsigned) const {
    if (isUnsigned) {
        switch (bitWidth) {
            case 8:
                return PrimitiveTypeAST::UINT8;
            case 16:
                return PrimitiveTypeAST::UINT16;
            case 32:
                return PrimitiveTypeAST::UINT32;
            case 64:
            default:
                return PrimitiveTypeAST::UINT64;
        }
    }

    switch (bitWidth) {
        case 8:
            return PrimitiveTypeAST::INT8;
        case 16:
            return PrimitiveTypeAST::INT16;
        case 32:
            return PrimitiveTypeAST::INT32;
        case 64:
        default:
            return PrimitiveTypeAST::INT64;
    }
}

llvm::AllocaInst* CodeGenerator::getNamedValue(const std::string& name) {
    auto it = NamedValues.find(name);
    if (it != NamedValues.end()) {
        return it->second;
    }
    return nullptr;
}

llvm::Type* CodeGenerator::getLLVMType(const TypeAST* typeAST) {
    auto primitiveType = getPrimitiveType(typeAST);
    if (!primitiveType) {
        return nullptr;
    }

    switch (primitiveType->getKind()) {
        case PrimitiveTypeAST::INT8:
        case PrimitiveTypeAST::UINT8:
            return llvm::Type::getInt8Ty(TheContext);
        case PrimitiveTypeAST::INT16:
        case PrimitiveTypeAST::UINT16:
            return llvm::Type::getInt16Ty(TheContext);
        case PrimitiveTypeAST::INT32:
        case PrimitiveTypeAST::UINT32:
            return llvm::Type::getInt32Ty(TheContext);
        case PrimitiveTypeAST::INT64:
        case PrimitiveTypeAST::UINT64:
            return llvm::Type::getInt64Ty(TheContext);
        case PrimitiveTypeAST::FLOAT32:
            return llvm::Type::getFloatTy(TheContext);
        case PrimitiveTypeAST::FLOAT64:
            return llvm::Type::getDoubleTy(TheContext);
        case PrimitiveTypeAST::FRACTIONAL32:
            return getFractionalLLVMType(PrimitiveTypeAST::FRACTIONAL32);
        case PrimitiveTypeAST::FRACTIONAL64:
            return getFractionalLLVMType(PrimitiveTypeAST::FRACTIONAL64);
        case PrimitiveTypeAST::BOOL:
            return llvm::Type::getInt1Ty(TheContext);
        case PrimitiveTypeAST::CHAR:
            return llvm::Type::getInt8Ty(TheContext);
        case PrimitiveTypeAST::STR:
            return llvm::PointerType::getUnqual(TheContext);
        case PrimitiveTypeAST::VOID:
            return llvm::Type::getVoidTy(TheContext);
        default:
            return nullptr;
    }
}

llvm::AllocaInst* CodeGenerator::createEntryBlockAlloca(llvm::Function* function, llvm::Type* type, const std::string& name) {
    llvm::IRBuilder<> tempBuilder(&function->getEntryBlock(), function->getEntryBlock().begin());
    return tempBuilder.CreateAlloca(type, nullptr, name);
}

llvm::Value* CodeGenerator::castValueToType(llvm::Value* value, llvm::Type* targetType) {
    if (!value || !targetType) {
        return nullptr;
    }

    llvm::Type* sourceType = value->getType();
    if (sourceType == targetType) {
        return value;
    }

    PrimitiveTypeAST::PrimitiveKind sourceKind;
    const bool hasSourceKind = getValuePrimitiveKind(value, sourceKind);

    if (sourceType->isStructTy() && targetType->isStructTy()) {
        const PrimitiveTypeAST::PrimitiveKind targetKind = getFractionalPrimitiveKindForType(targetType);
        if (hasSourceKind && isFractionalPrimitiveKind(sourceKind) && isFractionalPrimitiveKind(targetKind)) {
            llvm::Value* numerator = nullptr;
            llvm::Value* denominator = nullptr;
            if (!decomposeFractionValue(value, sourceKind, numerator, denominator)) {
                return nullptr;
            }
            return buildFractionValue(numerator, denominator, targetKind);
        }
    }

    if (sourceType->isIntegerTy() && targetType->isStructTy()) {
        const PrimitiveTypeAST::PrimitiveKind targetKind = getFractionalPrimitiveKindForType(targetType);
        if (isFractionalPrimitiveKind(targetKind)) {
            return castIntegerToFraction(value, targetKind);
        }
    }

    if (sourceType->isStructTy() && targetType->isFloatingPointTy()) {
        if (hasSourceKind && isFractionalPrimitiveKind(sourceKind)) {
            return castFractionToFloatingPoint(value, targetType);
        }
    }

    if (sourceType->isStructTy() && targetType->isIntegerTy()) {
        if (hasSourceKind && isFractionalPrimitiveKind(sourceKind)) {
            llvm::Value* numerator = nullptr;
            llvm::Value* denominator = nullptr;
            if (!decomposeFractionValue(value, sourceKind, numerator, denominator)) {
                return nullptr;
            }
            llvm::Value* quotient = Builder.CreateSDiv(numerator, denominator, "fr.toint");
            return castValueToType(quotient, targetType);
        }
    }

    if (sourceType->isFloatingPointTy() && targetType->isStructTy()) {
        return nullptr;
    }

    if (sourceType->isIntegerTy() && targetType->isIntegerTy()) {
        const unsigned sourceBits = sourceType->getIntegerBitWidth();
        const unsigned targetBits = targetType->getIntegerBitWidth();
        const bool sourceUnsigned = hasSourceKind && isUnsignedPrimitiveKind(sourceKind);
        if (sourceBits < targetBits) {
            return sourceUnsigned
                ? Builder.CreateZExt(value, targetType, "zexttmp")
                : Builder.CreateSExt(value, targetType, "sexttmp");
        }
        if (sourceBits > targetBits) {
            return Builder.CreateTrunc(value, targetType, "trunctmp");
        }
        return value;
    }

    if (sourceType->isIntegerTy() && targetType->isFloatingPointTy()) {
        return isUnsignedValue(value)
            ? Builder.CreateUIToFP(value, targetType, "uitofptmp")
            : Builder.CreateSIToFP(value, targetType, "sitofptmp");
    }

    if (sourceType->isFloatingPointTy() && targetType->isIntegerTy()) {
        return Builder.CreateFPToSI(value, targetType, "fptositmp");
    }

    if (sourceType->isFloatingPointTy() && targetType->isFloatingPointTy()) {
        if (sourceType->getPrimitiveSizeInBits() < targetType->getPrimitiveSizeInBits()) {
            return Builder.CreateFPExt(value, targetType, "fpexttmp");
        }
        return Builder.CreateFPTrunc(value, targetType, "fptrunctmp");
    }

    return nullptr;
}

llvm::Value* CodeGenerator::castToBoolean(llvm::Value* value) {
    if (!value) {
        return nullptr;
    }

    llvm::Type* type = value->getType();
    if (type->isIntegerTy(1)) {
        return value;
    }

    if (type->isIntegerTy()) {
        llvm::Value* zero = llvm::ConstantInt::get(type, 0);
        return Builder.CreateICmpNE(value, zero, "booltmp");
    }

    if (type->isFloatingPointTy()) {
        llvm::Value* zero = llvm::ConstantFP::get(type, 0.0);
        return Builder.CreateFCmpONE(value, zero, "booltmp");
    }

    if (isFractionalValue(value)) {
        PrimitiveTypeAST::PrimitiveKind kind;
        if (!getValuePrimitiveKind(value, kind)) {
            return nullptr;
        }

        llvm::Value* numerator = nullptr;
        llvm::Value* denominator = nullptr;
        if (!decomposeFractionValue(value, kind, numerator, denominator)) {
            return nullptr;
        }

        llvm::Value* zero = llvm::ConstantInt::get(numerator->getType(), 0, true);
        return Builder.CreateICmpNE(numerator, zero, "booltmp");
    }

    return nullptr;
}

llvm::FunctionCallee CodeGenerator::getStrcmpFunction() {
    llvm::Type* int8PointerType = llvm::PointerType::getUnqual(TheContext);
    llvm::FunctionType* strcmpType = llvm::FunctionType::get(
        llvm::Type::getInt32Ty(TheContext),
        {int8PointerType, int8PointerType},
        false
    );
    return TheModule->getOrInsertFunction("strcmp", strcmpType);
}

llvm::FunctionCallee CodeGenerator::getStrlenFunction() {
    llvm::FunctionType* strlenType = llvm::FunctionType::get(
        llvm::Type::getInt64Ty(TheContext),
        {llvm::PointerType::getUnqual(TheContext)},
        false
    );
    return TheModule->getOrInsertFunction("strlen", strlenType);
}

llvm::FunctionCallee CodeGenerator::getPrintfFunction() {
    llvm::Type* int8PointerType = llvm::PointerType::getUnqual(TheContext);
    llvm::FunctionType* printfType = llvm::FunctionType::get(
        llvm::Type::getInt32Ty(TheContext),
        {int8PointerType},
        true
    );
    return TheModule->getOrInsertFunction("printf", printfType);
}

// A literal reached here has no expected type and no typed operand next to
// it (those cases go through codegenWithExpectedType and visit(BinaryExprAST)),
// so it takes its default type.
llvm::Value* CodeGenerator::visit(IntegerExprAST& node) {
    return codegenConstantWithDefaultType(node);
}

llvm::Value* CodeGenerator::visit(FloatExprAST& node) {
    return codegenConstantWithDefaultType(node);
}

llvm::Value* CodeGenerator::visit(BoolExprAST& node) {
    llvm::Value* value = llvm::ConstantInt::get(TheContext, llvm::APInt(1, node.getValue() ? 1 : 0, false));
    setValuePrimitiveKind(value, PrimitiveTypeAST::BOOL);
    return value;
}

llvm::Value* CodeGenerator::visit(CharExprAST& node) {
    llvm::Value* value = llvm::ConstantInt::get(TheContext, llvm::APInt(8, static_cast<uint8_t>(node.getValue()), false));
    setValuePrimitiveKind(value, PrimitiveTypeAST::CHAR);
    return value;
}

llvm::Value* CodeGenerator::visit(StrExprAST& node) {
    llvm::Value* strPtr = Builder.CreateGlobalString(node.getValue(), "str.literal");
    setValuePrimitiveKind(strPtr, PrimitiveTypeAST::STR);
    return strPtr;
}

llvm::Value* CodeGenerator::visit(IdentifierExprAST& node) {
    llvm::AllocaInst* alloca = getNamedValue(node.getName());
    if (!alloca) {
        return logError("Unknown variable name");
    }

    llvm::Value* loadedValue = Builder.CreateLoad(alloca->getAllocatedType(), alloca, node.getName() + ".val");
    PrimitiveTypeAST::PrimitiveKind primitiveKind;
    if (getNamedPrimitiveKind(node.getName(), primitiveKind)) {
        setValuePrimitiveKind(loadedValue, primitiveKind);
    }

    return loadedValue;
}

// Prints `Error: <message>` to stderr and aborts, after flushing stdout so the
// program's earlier output isn't lost. Shared by every runtime check.
llvm::Function* CodeGenerator::getOrCreatePanicFunction() {
    if (llvm::Function* existing = TheModule->getFunction("bp.panic")) {
        return existing;
    }

    llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
    llvm::Type* int32Type = llvm::Type::getInt32Ty(TheContext);
    llvm::Type* voidType = llvm::Type::getVoidTy(TheContext);

    llvm::Function* panic = llvm::Function::Create(llvm::FunctionType::get(voidType, {pointerType}, false),
                                                   llvm::Function::InternalLinkage, "bp.panic", *TheModule);
    panic->setDoesNotReturn();

    llvm::IRBuilder<> builder(llvm::BasicBlock::Create(TheContext, "entry", panic));
    llvm::FunctionCallee fflushFunction = TheModule->getOrInsertFunction(
        "fflush", llvm::FunctionType::get(int32Type, {pointerType}, false));
    builder.CreateCall(fflushFunction, {llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(TheContext))});

    llvm::FunctionCallee dprintfFunction = TheModule->getOrInsertFunction(
        "dprintf", llvm::FunctionType::get(int32Type, {int32Type, pointerType}, true));
    llvm::Value* format = builder.CreateGlobalString("Error: %s\n", "panic.format");
    builder.CreateCall(dprintfFunction, {builder.getInt32(2), format, panic->getArg(0)});

    llvm::FunctionCallee abortFunction = TheModule->getOrInsertFunction("abort", llvm::FunctionType::get(voidType, false));
    builder.CreateCall(abortFunction);
    builder.CreateUnreachable();
    return panic;
}

// Aborts with `message` when `failed` is true at runtime. A check that is
// known to pass (a constant false) emits nothing.
void CodeGenerator::emitRuntimeCheck(llvm::Value* failed, const std::string& message) {
    if (auto* constant = llvm::dyn_cast<llvm::ConstantInt>(failed); constant && constant->isZero()) {
        return;
    }
    if (!CurrentFunction) {
        return;
    }

    llvm::BasicBlock* failBlock = llvm::BasicBlock::Create(TheContext, "check.fail", CurrentFunction);
    llvm::BasicBlock* okBlock = llvm::BasicBlock::Create(TheContext, "check.ok", CurrentFunction);
    Builder.CreateCondBr(failed, failBlock, okBlock);

    Builder.SetInsertPoint(failBlock);
    llvm::Value* text = Builder.CreateGlobalString(message, "check.message");
    Builder.CreateCall(getOrCreatePanicFunction(), {text});
    Builder.CreateUnreachable();

    Builder.SetInsertPoint(okBlock);
}

// Integer `+ - * / %` on two typed constants (`(u8) 200 + (u8) 100`),
// evaluated now: the checks that abort at runtime are compile errors here.
// Expressions of literals only never get here: see ConstantExpression.hpp.
llvm::Value* CodeGenerator::foldIntegerArithmetic(int op, const llvm::APInt& left, const llvm::APInt& right,
                                                  PrimitiveTypeAST::PrimitiveKind kind) {
    const bool isUnsigned = isUnsignedPrimitiveKind(kind);
    const std::string typeName = getPrimitiveTypeName(kind);
    bool overflow = false;
    llvm::APInt result;
    const char* operationName = "";
    switch (op) {
        case BinaryExprAST::PLUS:
            result = isUnsigned ? left.uadd_ov(right, overflow) : left.sadd_ov(right, overflow);
            operationName = "addition";
            break;
        case BinaryExprAST::MINUS:
            result = isUnsigned ? left.usub_ov(right, overflow) : left.ssub_ov(right, overflow);
            operationName = "subtraction";
            break;
        case BinaryExprAST::MULTIPLY:
            result = isUnsigned ? left.umul_ov(right, overflow) : left.smul_ov(right, overflow);
            operationName = "multiplication";
            break;
        case BinaryExprAST::DIVIDE:
        case BinaryExprAST::MODULO: {
            const bool isDivide = op == BinaryExprAST::DIVIDE;
            if (right.isZero()) {
                return logError(isDivide ? "Division by zero in a constant expression" : "Modulo by zero in a constant expression");
            }
            if (isUnsigned) {
                result = isDivide ? left.udiv(right) : left.urem(right);
            } else if (isDivide) {
                result = left.sdiv_ov(right, overflow);
                operationName = "division (MIN / -1)";
            } else {
                result = right.isAllOnes() ? llvm::APInt(left.getBitWidth(), 0) : left.srem(right);
            }
            break;
        }
        default:
            return logError("Invalid integer arithmetic operator");
    }
    if (overflow) {
        return logError(("Integer overflow in " + typeName + " " + operationName + " in a constant expression").c_str());
    }

    llvm::Value* value = llvm::ConstantInt::get(TheContext, result);
    setValuePrimitiveKind(value, kind);
    return value;
}

// Integer `+ - * / %` on operands of one type. Overflow, division by zero and
// `MIN / -1` abort. `/` truncates toward zero and `%` takes the sign of the
// dividend (LLVM's sdiv/srem); `MIN % -1` is 0.
llvm::Value* CodeGenerator::createCheckedIntegerArithmetic(int op, llvm::Value* left, llvm::Value* right, bool isUnsigned, unsigned bits) {
    const PrimitiveTypeAST::PrimitiveKind kind = getIntegerPrimitiveKind(bits, isUnsigned);
    const std::string typeName = getPrimitiveTypeName(kind);
    llvm::Type* type = left->getType();
    llvm::Value* result = nullptr;

    auto* leftConstant = llvm::dyn_cast<llvm::ConstantInt>(left);
    auto* rightConstant = llvm::dyn_cast<llvm::ConstantInt>(right);
    if (leftConstant && rightConstant) {
        return foldIntegerArithmetic(op, leftConstant->getValue(), rightConstant->getValue(), kind);
    }

    switch (op) {
        case BinaryExprAST::PLUS:
        case BinaryExprAST::MINUS:
        case BinaryExprAST::MULTIPLY: {
            llvm::Intrinsic::ID intrinsic;
            const char* operationName;
            if (op == BinaryExprAST::PLUS) {
                intrinsic = isUnsigned ? llvm::Intrinsic::uadd_with_overflow : llvm::Intrinsic::sadd_with_overflow;
                operationName = "addition";
            } else if (op == BinaryExprAST::MINUS) {
                intrinsic = isUnsigned ? llvm::Intrinsic::usub_with_overflow : llvm::Intrinsic::ssub_with_overflow;
                operationName = "subtraction";
            } else {
                intrinsic = isUnsigned ? llvm::Intrinsic::umul_with_overflow : llvm::Intrinsic::smul_with_overflow;
                operationName = "multiplication";
            }
            llvm::Value* resultWithOverflow = Builder.CreateIntrinsic(intrinsic, {type}, {left, right}, nullptr, "arith");
            result = Builder.CreateExtractValue(resultWithOverflow, 0, "arith.val");
            llvm::Value* overflowed = Builder.CreateExtractValue(resultWithOverflow, 1, "arith.ovf");
            emitRuntimeCheck(overflowed, "Integer overflow in " + typeName + " " + operationName);
            break;
        }

        case BinaryExprAST::DIVIDE:
        case BinaryExprAST::MODULO: {
            const bool isDivide = op == BinaryExprAST::DIVIDE;
            llvm::Value* isZero = Builder.CreateICmpEQ(right, llvm::ConstantInt::get(type, 0), "div.zero");
            emitRuntimeCheck(isZero, isDivide ? "Division by zero" : "Modulo by zero");

            if (isUnsigned) {
                result = isDivide ? Builder.CreateUDiv(left, right, "udivtmp") : Builder.CreateURem(left, right, "uremtmp");
                break;
            }

            llvm::Value* isMinusOne = Builder.CreateICmpEQ(right, llvm::ConstantInt::getSigned(type, -1), "div.minus.one");
            if (isDivide) {
                llvm::Value* isMin = Builder.CreateICmpEQ(left, llvm::ConstantInt::get(TheContext, llvm::APInt::getSignedMinValue(bits)), "div.min");
                emitRuntimeCheck(Builder.CreateAnd(isMin, isMinusOne), "Integer overflow in " + typeName + " division (MIN / -1)");
                result = Builder.CreateSDiv(left, right, "sdivtmp");
            } else {
                // x % -1 is always 0, but srem traps on MIN % -1: divide by 1 instead.
                llvm::Value* divisor = Builder.CreateSelect(isMinusOne, llvm::ConstantInt::get(type, 1), right, "rem.divisor");
                result = Builder.CreateSRem(left, divisor, "sremtmp");
            }
            break;
        }

        default:
            return logError("Invalid integer arithmetic operator");
    }

    setValuePrimitiveKind(result, kind);
    return result;
}

// Integer values the bitwise operators accept: not `bool` (an i1) and not
// `char`, which is an i8 but not a number.
bool CodeGenerator::isBitwiseIntegerOperand(llvm::Value* value) const {
    if (!value->getType()->isIntegerTy() || value->getType()->isIntegerTy(1)) {
        return false;
    }
    PrimitiveTypeAST::PrimitiveKind kind;
    return !getValuePrimitiveKind(value, kind) || isIntegerPrimitiveKind(kind);
}

// `value << amount` and `value >> amount` in the type of `value`. An amount
// outside 0 to bits - 1 aborts. `>>` is arithmetic for signed and logical for
// unsigned types; bits shifted out of `<<` are dropped.
llvm::Value* CodeGenerator::createCheckedShift(int op, llvm::Value* value, llvm::Value* amount) {
    if (!isBitwiseIntegerOperand(value) || !isBitwiseIntegerOperand(amount)) {
        return logError("Shift operators << and >> require integer operands");
    }

    PrimitiveTypeAST::PrimitiveKind kind;
    const unsigned bits = value->getType()->getIntegerBitWidth();
    if (!getValuePrimitiveKind(value, kind)) {
        kind = getIntegerPrimitiveKind(bits, false);
    }

    // Compared as unsigned, a negative amount is out of range too. Every bit
    // width up to 64 fits in the amount's type, even an i8.
    llvm::Type* amountType = amount->getType();
    llvm::Value* outOfRange = Builder.CreateICmpUGE(amount, llvm::ConstantInt::get(amountType, bits), "shift.range");
    emitRuntimeCheck(outOfRange, "Shift amount out of range for " + getPrimitiveTypeName(kind)
                                     + " (must be 0 to " + std::to_string(bits - 1) + ")");

    // In range, the amount fits any width, so truncating it loses nothing.
    amount = Builder.CreateZExtOrTrunc(amount, value->getType(), "shift.amount");
    llvm::Value* result = nullptr;
    if (op == BinaryExprAST::SHIFT_LEFT) {
        result = Builder.CreateShl(value, amount, "shltmp");
    } else if (isUnsignedPrimitiveKind(kind)) {
        result = Builder.CreateLShr(value, amount, "lshrtmp");
    } else {
        result = Builder.CreateAShr(value, amount, "ashrtmp");
    }
    setValuePrimitiveKind(result, kind);
    return result;
}

// The primitive type of `value`: the one recorded for it, or else the one its
// LLVM type implies (comparisons and float arithmetic don't record one).
PrimitiveTypeAST::PrimitiveKind CodeGenerator::inferPrimitiveKind(llvm::Value* value) const {
    PrimitiveTypeAST::PrimitiveKind kind;
    if (getValuePrimitiveKind(value, kind)) {
        return kind;
    }
    llvm::Type* type = value->getType();
    if (type->isIntegerTy(1)) {
        return PrimitiveTypeAST::BOOL;
    }
    if (type->isFloatTy()) {
        return PrimitiveTypeAST::FLOAT32;
    }
    if (type->isDoubleTy()) {
        return PrimitiveTypeAST::FLOAT64;
    }
    if (type->isIntegerTy()) {
        return getIntegerPrimitiveKind(type->getIntegerBitWidth(), false);
    }
    if (type->isStructTy()) {
        return getFractionalPrimitiveKindForType(type);
    }
    return PrimitiveTypeAST::STR;
}

llvm::Type* CodeGenerator::getLLVMType(PrimitiveTypeAST::PrimitiveKind kind) {
    const PrimitiveTypeAST type(kind);
    return getLLVMType(&type);
}

// The conversions that happen implicitly: those that never lose information
// (the "widens implicitly" column of operators.md). An integer widens to a
// fraction when it fits the fraction's numerator.
bool CodeGenerator::isLosslessWidening(PrimitiveTypeAST::PrimitiveKind from, PrimitiveTypeAST::PrimitiveKind to) const {
    if (from == to) {
        return true;
    }
    if (isIntegerPrimitiveKind(from)) {
        const unsigned fromBits = getIntegerBitWidth(from);
        const bool fromUnsigned = isUnsignedPrimitiveKind(from);
        if (isIntegerPrimitiveKind(to)) {
            const bool toUnsigned = isUnsignedPrimitiveKind(to);
            return getIntegerBitWidth(to) > fromBits && (fromUnsigned || !toUnsigned);
        }
        if (to == PrimitiveTypeAST::FLOAT32) {
            return fromBits <= 16;
        }
        if (to == PrimitiveTypeAST::FLOAT64) {
            return fromBits <= 32;
        }
        if (isFractionalPrimitiveKind(to)) {
            const unsigned componentBits = getFractionalComponentBitWidth(to);
            return fromUnsigned ? fromBits < componentBits : fromBits <= componentBits;
        }
        return false;
    }
    return (from == PrimitiveTypeAST::FLOAT32 && to == PrimitiveTypeAST::FLOAT64)
        || (from == PrimitiveTypeAST::FRACTIONAL32 && to == PrimitiveTypeAST::FRACTIONAL64);
}

// The conversions `(T) x` can write: between numeric types, and between
// `char` and integers. Float to fraction isn't supported yet.
bool CodeGenerator::canCast(PrimitiveTypeAST::PrimitiveKind from, PrimitiveTypeAST::PrimitiveKind to) const {
    if (from == to) {
        return true;
    }
    auto isNumeric = [&](PrimitiveTypeAST::PrimitiveKind kind) {
        return isIntegerPrimitiveKind(kind) || isFloatPrimitiveKind(kind) || isFractionalPrimitiveKind(kind);
    };
    if (from == PrimitiveTypeAST::CHAR || to == PrimitiveTypeAST::CHAR) {
        return isIntegerPrimitiveKind(from) || isIntegerPrimitiveKind(to);
    }
    if (isFloatPrimitiveKind(from) && isFractionalPrimitiveKind(to)) {
        return false;
    }
    return isNumeric(from) && isNumeric(to);
}

// Converts `value` for a place of type `targetKind` (a declaration, assignment,
// array element, loop bound or variable, or case label). Only lossless widening
// is implicit. Constant expressions never get here untyped: they are converted
// exactly by codegenWithExpectedType.
llvm::Value* CodeGenerator::convertImplicitly(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind targetKind) {
    const PrimitiveTypeAST::PrimitiveKind sourceKind = inferPrimitiveKind(value);
    if (sourceKind == targetKind) {
        return value;
    }
    llvm::Type* targetType = getLLVMType(targetKind);
    const std::string sourceName = getPrimitiveTypeName(sourceKind);
    const std::string targetName = getPrimitiveTypeName(targetKind);

    if (!isLosslessWidening(sourceKind, targetKind)) {
        const std::string message = canCast(sourceKind, targetKind)
            ? "Cannot implicitly convert " + sourceName + " to " + targetName
                + " (the conversion can lose information); write an explicit cast: (" + targetName + ") value"
            : "Cannot convert " + sourceName + " to " + targetName;
        logError(message.c_str());
        return nullptr;
    }

    llvm::Value* converted = castValueToType(value, targetType);
    if (!converted) {
        logError(("Cannot convert " + sourceName + " to " + targetName).c_str());
        return nullptr;
    }
    setValuePrimitiveKind(converted, targetKind);
    return converted;
}

// Turns the result of a cast's range check into a compile error when it is
// known to fail, and into a runtime abort otherwise. Returns false on the
// compile error.
bool CodeGenerator::checkCastInRange(llvm::Value* failed, const std::string& description) {
    if (auto* constant = llvm::dyn_cast<llvm::ConstantInt>(failed)) {
        if (constant->isOne()) {
            logError(("Constant out of range in cast from " + description).c_str());
            return false;
        }
        return true;
    }
    emitRuntimeCheck(failed, "Value out of range in cast from " + description);
    return true;
}

// Integer (or `char`, an unsigned code unit) to integer or `char`. A value
// the target can't represent aborts: it must convert back to itself, with
// the same sign.
llvm::Value* CodeGenerator::createCheckedIntegerCast(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind sourceKind,
                                                     PrimitiveTypeAST::PrimitiveKind targetKind, const std::string& description) {
    const bool sourceSigned = isIntegerPrimitiveKind(sourceKind) && !isUnsignedPrimitiveKind(sourceKind);
    const bool targetSigned = isIntegerPrimitiveKind(targetKind) && !isUnsignedPrimitiveKind(targetKind);
    llvm::Type* sourceType = value->getType();
    llvm::Type* targetType = getLLVMType(targetKind);
    auto resize = [&](llvm::Value* v, llvm::Type* type, bool isSigned) {
        return isSigned ? Builder.CreateSExtOrTrunc(v, type, "cast.int") : Builder.CreateZExtOrTrunc(v, type, "cast.int");
    };

    llvm::Value* result = resize(value, targetType, sourceSigned);
    if (!isLosslessWidening(sourceKind, targetKind)) {
        llvm::Value* roundTrip = resize(result, sourceType, targetSigned);
        llvm::Value* failed = Builder.CreateICmpNE(roundTrip, value, "cast.lost");
        if (sourceSigned != targetSigned) {
            llvm::Value* sourceNegative = sourceSigned
                ? Builder.CreateICmpSLT(value, llvm::ConstantInt::get(sourceType, 0), "cast.src.neg")
                : Builder.getFalse();
            llvm::Value* targetNegative = targetSigned
                ? Builder.CreateICmpSLT(result, llvm::ConstantInt::get(targetType, 0), "cast.dst.neg")
                : Builder.getFalse();
            failed = Builder.CreateOr(failed, Builder.CreateICmpNE(sourceNegative, targetNegative), "cast.sign");
        }
        if (!checkCastInRange(failed, description)) {
            return nullptr;
        }
    }
    setValuePrimitiveKind(result, targetKind);
    return result;
}

// Float to integer: truncates toward zero. NaN, infinities and values out of
// the target's range abort.
llvm::Value* CodeGenerator::createCheckedFloatToIntegerCast(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind targetKind,
                                                            const std::string& description) {
    const unsigned bits = getIntegerBitWidth(targetKind);
    const bool targetUnsigned = isUnsignedPrimitiveKind(targetKind);
    llvm::Type* floatType = value->getType();
    llvm::Type* targetType = getLLVMType(targetKind);
    const llvm::fltSemantics& semantics = floatType->getFltSemantics();

    // The truncated value must be in [lower, upper). Truncation keeps every
    // v < upper below it, and lifts exactly the v > lower - 1 to lower or more;
    // when lower - 1 has no exact float, no float lies between it and lower,
    // so v >= lower says the same. upper is a power of two, exact in every type.
    const llvm::APInt lower = targetUnsigned ? llvm::APInt(bits + 1, 0) : llvm::APInt::getSignedMinValue(bits).sext(bits + 1);
    llvm::APFloat upper(semantics);
    upper.convertFromAPInt(llvm::APInt::getOneBitSet(bits + 1, targetUnsigned ? bits : bits - 1), false, llvm::APFloat::rmTowardZero);
    llvm::APFloat lowerBound(semantics);
    bool lowerIsExclusive = lowerBound.convertFromAPInt(lower - 1, true, llvm::APFloat::rmTowardZero) == llvm::APFloat::opOK;
    if (!lowerIsExclusive) {
        lowerBound.convertFromAPInt(lower, true, llvm::APFloat::rmTowardZero);
    }

    llvm::Value* failed = nullptr;
    if (auto* constant = llvm::dyn_cast<llvm::ConstantFP>(value)) {
        const llvm::APFloat& number = constant->getValueAPF();
        const bool aboveLower = lowerIsExclusive ? number.compare(lowerBound) == llvm::APFloat::cmpGreaterThan
                                                 : number.compare(lowerBound) != llvm::APFloat::cmpLessThan
                                                       && number.compare(lowerBound) != llvm::APFloat::cmpUnordered;
        const bool belowUpper = number.compare(upper) == llvm::APFloat::cmpLessThan;
        failed = Builder.getInt1(!(aboveLower && belowUpper));
    } else {
        llvm::Value* lowerValue = llvm::ConstantFP::get(floatType, lowerBound);
        llvm::Value* aboveLower = lowerIsExclusive ? Builder.CreateFCmpOGT(value, lowerValue, "cast.lower")
                                                   : Builder.CreateFCmpOGE(value, lowerValue, "cast.lower");
        llvm::Value* belowUpper = Builder.CreateFCmpOLT(value, llvm::ConstantFP::get(floatType, upper), "cast.upper");
        // Ordered comparisons are false for NaN, so NaN fails too.
        failed = Builder.CreateNot(Builder.CreateAnd(aboveLower, belowUpper), "cast.range");
    }
    if (!checkCastInRange(failed, description)) {
        return nullptr;
    }

    llvm::Value* result = targetUnsigned ? Builder.CreateFPToUI(value, targetType, "cast.fptoui")
                                         : Builder.CreateFPToSI(value, targetType, "cast.fptosi");
    setValuePrimitiveKind(result, targetKind);
    return result;
}

// `(T) value`. Integer and fraction targets check that the value fits (see
// operators.md, "Conversions between primitives"); float targets round.
llvm::Value* CodeGenerator::createCheckedCast(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind sourceKind,
                                              PrimitiveTypeAST::PrimitiveKind targetKind) {
    if (sourceKind == targetKind) {
        return value;
    }
    const std::string description = getPrimitiveTypeName(sourceKind) + " to " + getPrimitiveTypeName(targetKind);
    if (!canCast(sourceKind, targetKind)) {
        logError(("Cannot cast " + description).c_str());
        return nullptr;
    }

    auto isIntegerLike = [&](PrimitiveTypeAST::PrimitiveKind kind) {
        return isIntegerPrimitiveKind(kind) || kind == PrimitiveTypeAST::CHAR;
    };
    auto componentKind = [&](PrimitiveTypeAST::PrimitiveKind fractionKind) {
        return getIntegerPrimitiveKind(getFractionalComponentBitWidth(fractionKind), false);
    };

    llvm::Value* result = nullptr;
    if (isIntegerLike(sourceKind) && isIntegerLike(targetKind)) {
        return createCheckedIntegerCast(value, sourceKind, targetKind, description);
    }
    if (isFloatPrimitiveKind(sourceKind) && isIntegerPrimitiveKind(targetKind)) {
        return createCheckedFloatToIntegerCast(value, targetKind, description);
    }

    if (isFractionalPrimitiveKind(sourceKind) && !isFloatPrimitiveKind(targetKind)) {
        llvm::Value* numerator = nullptr;
        llvm::Value* denominator = nullptr;
        if (!decomposeFractionValue(value, sourceKind, numerator, denominator)) {
            return logError("Invalid fraction value in cast");
        }
        if (isIntegerPrimitiveKind(targetKind)) {
            // The denominator is positive, so sdiv truncates toward zero.
            llvm::Value* quotient = Builder.CreateSDiv(numerator, denominator, "cast.fr.quot");
            return createCheckedIntegerCast(quotient, componentKind(sourceKind), targetKind, description);
        }
        // Fraction to fraction: both components must fit.
        if (isLosslessWidening(sourceKind, targetKind)) {
            result = castValueToType(value, getLLVMType(targetKind));
        } else {
            numerator = createCheckedIntegerCast(numerator, componentKind(sourceKind), componentKind(targetKind), description);
            denominator = numerator ? createCheckedIntegerCast(denominator, componentKind(sourceKind), componentKind(targetKind), description) : nullptr;
            result = denominator ? buildFractionValue(numerator, denominator, targetKind) : nullptr;
        }
    } else if (isIntegerPrimitiveKind(sourceKind) && isFractionalPrimitiveKind(targetKind)) {
        llvm::Value* numerator = createCheckedIntegerCast(value, sourceKind, componentKind(targetKind), description);
        if (numerator) {
            result = buildFractionValue(numerator, llvm::ConstantInt::get(numerator->getType(), 1), targetKind);
        }
    } else {
        // To a float: rounds to the nearest value.
        result = castValueToType(value, getLLVMType(targetKind));
    }

    if (!result) {
        return nullptr;
    }
    setValuePrimitiveKind(result, targetKind);
    return result;
}

llvm::Value* CodeGenerator::visit(CastExprAST& node) {
    const PrimitiveTypeAST* targetType = getPrimitiveType(node.getType());
    if (!targetType) {
        return logError("Invalid cast target type");
    }

    // A constant operand takes its default type: `(u8) 300` is a cast from i32.
    llvm::Value* value = node.getOperand()->codegen(*this);
    if (!value) {
        return nullptr;
    }
    return createCheckedCast(value, inferPrimitiveKind(value), targetType->getKind());
}

// Generates `expr` for a place of type `kind` (a variable, array element,
// loop bound or case label). A constant expression is converted to `kind`
// exactly, so `u8 e = 250;` works and `i32 x = 7/2;` doesn't. Anything else is
// generated as usual and still needs convertImplicitly.
llvm::Value* CodeGenerator::codegenWithExpectedType(ExprAST& expr, PrimitiveTypeAST::PrimitiveKind kind) {
    const ConstantResult constant = evaluateConstantExpression(expr);
    if (constant.state == ConstantResult::Error) {
        return logError(constant.error.c_str());
    }
    if (constant.state == ConstantResult::Value) {
        return materializeConstant(constant.value, kind, false);
    }
    return expr.codegen(*this);
}

// Whether the constant is a value of type `kind`. With `exact`, a float type
// must hold it exactly (operands); without, it is rounded (stored values).
// A constant with a decimal literal in it is never an integer.
bool CodeGenerator::constantFitsKind(const ConstantValue& constant, PrimitiveTypeAST::PrimitiveKind kind, bool exact,
                                     std::string* whyNot) {
    const Rational& value = constant.value;
    const std::string valueText = value.toString();
    auto fail = [&](const std::string& reason) {
        if (whyNot) {
            *whyNot = reason;
        }
        return false;
    };
    auto fitsInteger = [&](const llvm::APInt& number, PrimitiveTypeAST::PrimitiveKind integerKind) {
        const unsigned bits = getIntegerBitWidth(integerKind);
        return isUnsignedPrimitiveKind(integerKind) ? !number.isNegative() && number.getActiveBits() <= bits
                                                   : number.isSignedIntN(bits);
    };

    if (isIntegerPrimitiveKind(kind)) {
        if (constant.hasDecimalLiteral) {
            return fail("A decimal constant does not convert to " + getPrimitiveTypeName(kind));
        }
        if (!value.isInteger()) {
            return fail("Constant " + valueText + " is not an integer, so it can't be " + getPrimitiveTypeName(kind));
        }
        if (!fitsInteger(value.numerator, kind)) {
            return fail("Constant " + valueText + " does not fit in " + getPrimitiveTypeName(kind));
        }
        return true;
    }
    if (isFractionalPrimitiveKind(kind)) {
        const PrimitiveTypeAST::PrimitiveKind componentKind = getIntegerPrimitiveKind(getFractionalComponentBitWidth(kind), false);
        if (!fitsInteger(value.numerator, componentKind) || !fitsInteger(value.denominator, componentKind)) {
            return fail("Constant " + valueText + " does not fit in " + getPrimitiveTypeName(kind)
                        + " (numerator and denominator must fit " + getPrimitiveTypeName(componentKind) + ")");
        }
        return true;
    }
    if (isFloatPrimitiveKind(kind)) {
        if (exact) {
            llvm::APFloat number(getLLVMType(kind)->getFltSemantics());
            llvm::APFloat denominator(getLLVMType(kind)->getFltSemantics());
            return number.convertFromAPInt(value.numerator, true, llvm::APFloat::rmNearestTiesToEven) == llvm::APFloat::opOK
                && denominator.convertFromAPInt(value.denominator, true, llvm::APFloat::rmNearestTiesToEven) == llvm::APFloat::opOK
                && number.divide(denominator, llvm::APFloat::rmNearestTiesToEven) == llvm::APFloat::opOK;
        }
        return true;
    }
    return fail("Cannot convert the constant " + valueText + " to " + getPrimitiveTypeName(kind));
}

// The constant as a value of type `kind`, or a compile error when that type
// doesn't hold it (see constantFitsKind).
llvm::Value* CodeGenerator::materializeConstant(const ConstantValue& constant, PrimitiveTypeAST::PrimitiveKind kind, bool exact) {
    std::string whyNot;
    if (!constantFitsKind(constant, kind, exact, &whyNot)) {
        return logError(whyNot.c_str());
    }
    const Rational& value = constant.value;
    llvm::Type* type = getLLVMType(kind);
    llvm::Value* result = nullptr;
    if (isIntegerPrimitiveKind(kind)) {
        result = llvm::ConstantInt::get(type, value.numerator.trunc(getIntegerBitWidth(kind)));
    } else if (isFractionalPrimitiveKind(kind)) {
        const unsigned componentBits = getFractionalComponentBitWidth(kind);
        result = llvm::ConstantStruct::get(llvm::cast<llvm::StructType>(type),
                                           {llvm::ConstantInt::get(TheContext, value.numerator.trunc(componentBits)),
                                            llvm::ConstantInt::get(TheContext, value.denominator.trunc(componentBits))});
    } else {
        // Rounded once from a 113-bit quotient; the numerator and denominator
        // of every literal that fits a u64 convert to it exactly.
        llvm::APFloat number(llvm::APFloat::IEEEquad());
        llvm::APFloat denominator(llvm::APFloat::IEEEquad());
        number.convertFromAPInt(value.numerator, true, llvm::APFloat::rmNearestTiesToEven);
        denominator.convertFromAPInt(value.denominator, true, llvm::APFloat::rmNearestTiesToEven);
        number.divide(denominator, llvm::APFloat::rmNearestTiesToEven);
        bool losesInfo = false;
        number.convert(type->getFltSemantics(), llvm::APFloat::rmNearestTiesToEven, &losesInfo);
        result = llvm::ConstantFP::get(type, number);
    }
    setValuePrimitiveKind(result, kind);
    return result;
}

// The type of a constant with nothing to give it one: i32, or i64, then u64
// if it doesn't fit; fr64 when it isn't an integer; f64 when it has a
// decimal literal in it.
llvm::Value* CodeGenerator::materializeConstantWithDefaultType(const ConstantValue& constant) {
    if (constant.hasDecimalLiteral) {
        return materializeConstant(constant, PrimitiveTypeAST::FLOAT64, false);
    }
    if (!constant.value.isInteger()) {
        return materializeConstant(constant, PrimitiveTypeAST::FRACTIONAL64, false);
    }
    for (PrimitiveTypeAST::PrimitiveKind kind : {PrimitiveTypeAST::INT32, PrimitiveTypeAST::INT64}) {
        if (constantFitsKind(constant, kind, false, nullptr)) {
            return materializeConstant(constant, kind, false);
        }
    }
    return materializeConstant(constant, PrimitiveTypeAST::UINT64, false);
}

llvm::Value* CodeGenerator::codegenConstantWithDefaultType(ExprAST& expr) {
    const ConstantResult constant = evaluateConstantExpression(expr);
    if (constant.state == ConstantResult::Error) {
        return logError(constant.error.c_str());
    }
    return materializeConstantWithDefaultType(constant.value);
}

// A constant operand next to an operand of type `otherKind` takes that type
// when it holds the constant exactly, so `x + 1` on a u8 is a u8 addition and
// `y * 0.5` on an f32 an f32 multiplication. Otherwise it takes its default
// type, and the operands meet by widening (`x + 300` widens x to i32).
llvm::Value* CodeGenerator::materializeConstantOperand(const ConstantValue& constant, PrimitiveTypeAST::PrimitiveKind otherKind) {
    if (constantFitsKind(constant, otherKind, true, nullptr)) {
        return materializeConstant(constant, otherKind, true);
    }
    return materializeConstantWithDefaultType(constant);
}

llvm::Value* CodeGenerator::reportNoOperation(int op, PrimitiveTypeAST::PrimitiveKind left, PrimitiveTypeAST::PrimitiveKind right) {
    const std::string symbol = getBinaryOperatorSymbol(op);
    std::string message = "No operation '" + symbol + "' for " + getPrimitiveTypeName(left);
    if (left != right) {
        message += " and " + getPrimitiveTypeName(right);
        if (canCast(left, right) || canCast(right, left)) {
            message += " (neither widens to the other without loss); cast one operand to the type to compute in";
        }
    }
    return logError(message.c_str());
}

// Converts both operands to one type, the way operator lookup does: when one
// widens losslessly to the other's type (operators.md, "Widening during
// lookup"). There is never a third, common type: `i8 + u16` is an error.
std::optional<PrimitiveTypeAST::PrimitiveKind> CodeGenerator::unifyOperandTypes(int op, llvm::Value*& left, llvm::Value*& right) {
    const PrimitiveTypeAST::PrimitiveKind leftKind = inferPrimitiveKind(left);
    const PrimitiveTypeAST::PrimitiveKind rightKind = inferPrimitiveKind(right);
    PrimitiveTypeAST::PrimitiveKind common;
    if (isLosslessWidening(leftKind, rightKind)) {
        common = rightKind;
    } else if (isLosslessWidening(rightKind, leftKind)) {
        common = leftKind;
    } else {
        reportNoOperation(op, leftKind, rightKind);
        return std::nullopt;
    }

    llvm::Type* commonType = getLLVMType(common);
    for (llvm::Value** operand : {&left, &right}) {
        if (inferPrimitiveKind(*operand) != common) {
            *operand = castValueToType(*operand, commonType);
            if (!*operand) {
                logError("Operand conversion failed");
                return std::nullopt;
            }
            setValuePrimitiveKind(*operand, common);
        }
    }
    return common;
}

// `a && b` and `a || b` evaluate `b` only when `a` doesn't decide the result.
llvm::Value* CodeGenerator::codegenShortCircuit(BinaryExprAST& node) {
    const bool isAnd = node.getOp() == BinaryExprAST::LOGICAL_AND;
    const char* operatorName = isAnd ? "Logical AND" : "Logical OR";
    if (!CurrentFunction) {
        return logError("Logical operator outside of function");
    }

    llvm::Value* leftValue = node.getLHS()->codegen(*this);
    if (!leftValue) {
        return nullptr;
    }
    llvm::Value* leftBool = castToBoolean(leftValue);
    if (!leftBool) {
        return logError((std::string(operatorName) + " requires boolean-compatible operands").c_str());
    }

    llvm::BasicBlock* leftEndBlock = Builder.GetInsertBlock();
    llvm::BasicBlock* rightBlock = llvm::BasicBlock::Create(TheContext, isAnd ? "and.rhs" : "or.rhs", CurrentFunction);
    llvm::BasicBlock* mergeBlock = llvm::BasicBlock::Create(TheContext, isAnd ? "and.end" : "or.end", CurrentFunction);
    if (isAnd) {
        Builder.CreateCondBr(leftBool, rightBlock, mergeBlock);
    } else {
        Builder.CreateCondBr(leftBool, mergeBlock, rightBlock);
    }

    Builder.SetInsertPoint(rightBlock);
    llvm::Value* rightValue = node.getRHS()->codegen(*this);
    if (!rightValue) {
        return nullptr;
    }
    llvm::Value* rightBool = castToBoolean(rightValue);
    if (!rightBool) {
        return logError((std::string(operatorName) + " requires boolean-compatible operands").c_str());
    }
    llvm::BasicBlock* rightEndBlock = Builder.GetInsertBlock(); // the right side may have added blocks
    Builder.CreateBr(mergeBlock);

    Builder.SetInsertPoint(mergeBlock);
    llvm::PHINode* result = Builder.CreatePHI(llvm::Type::getInt1Ty(TheContext), 2, isAnd ? "andtmp" : "ortmp");
    result->addIncoming(isAnd ? Builder.getFalse() : Builder.getTrue(), leftEndBlock);
    result->addIncoming(rightBool, rightEndBlock);
    setValuePrimitiveKind(result, PrimitiveTypeAST::BOOL);
    return result;
}

// `+ - * /` on two floats of one type.
llvm::Value* CodeGenerator::createFloatArithmetic(int op, llvm::Value* left, llvm::Value* right) {
    switch (op) {
        case BinaryExprAST::PLUS:
            return Builder.CreateFAdd(left, right, "faddtmp");
        case BinaryExprAST::MINUS:
            return Builder.CreateFSub(left, right, "fsubtmp");
        case BinaryExprAST::MULTIPLY:
            return Builder.CreateFMul(left, right, "fmultmp");
        case BinaryExprAST::DIVIDE:
            return Builder.CreateFDiv(left, right, "fdivtmp");
        default:
            return logError("Invalid floating-point arithmetic operator");
    }
}

// Comparison of two floats of one type.
llvm::Value* CodeGenerator::createFloatComparison(int op, llvm::Value* left, llvm::Value* right) {
    switch (op) {
        case BinaryExprAST::LESS_THAN:
            return Builder.CreateFCmpOLT(left, right, "fcmp");
        case BinaryExprAST::LESS_EQUAL:
            return Builder.CreateFCmpOLE(left, right, "fcmp");
        case BinaryExprAST::GREATER_THAN:
            return Builder.CreateFCmpOGT(left, right, "fcmp");
        case BinaryExprAST::GREATER_EQUAL:
            return Builder.CreateFCmpOGE(left, right, "fcmp");
        case BinaryExprAST::EQUAL:
            return Builder.CreateFCmpOEQ(left, right, "fcmp");
        case BinaryExprAST::NOT_EQUAL:
            return Builder.CreateFCmpONE(left, right, "fcmp");
        default:
            return logError("Invalid comparison operator");
    }
}

// Comparison of two integers of one LLVM type, signed or unsigned.
llvm::Value* CodeGenerator::createIntegerComparison(int op, llvm::Value* left, llvm::Value* right, bool isUnsigned) {
    switch (op) {
        case BinaryExprAST::LESS_THAN:
            return isUnsigned ? Builder.CreateICmpULT(left, right, "icmp") : Builder.CreateICmpSLT(left, right, "icmp");
        case BinaryExprAST::LESS_EQUAL:
            return isUnsigned ? Builder.CreateICmpULE(left, right, "icmp") : Builder.CreateICmpSLE(left, right, "icmp");
        case BinaryExprAST::GREATER_THAN:
            return isUnsigned ? Builder.CreateICmpUGT(left, right, "icmp") : Builder.CreateICmpSGT(left, right, "icmp");
        case BinaryExprAST::GREATER_EQUAL:
            return isUnsigned ? Builder.CreateICmpUGE(left, right, "icmp") : Builder.CreateICmpSGE(left, right, "icmp");
        case BinaryExprAST::EQUAL:
            return Builder.CreateICmpEQ(left, right, "icmp");
        case BinaryExprAST::NOT_EQUAL:
            return Builder.CreateICmpNE(left, right, "icmp");
        default:
            return logError("Invalid comparison operator");
    }
}

// `&`, `|` and `^` on two values of one LLVM type.
llvm::Value* CodeGenerator::createBitwiseOperation(int op, llvm::Value* left, llvm::Value* right) {
    switch (op) {
        case BinaryExprAST::BIT_AND:
            return Builder.CreateAnd(left, right, "andtmp");
        case BinaryExprAST::BIT_OR:
            return Builder.CreateOr(left, right, "ortmp");
        case BinaryExprAST::BIT_XOR:
            return Builder.CreateXor(left, right, "xortmp");
        default:
            return logError("Invalid bitwise operator");
    }
}

llvm::Value* CodeGenerator::codegenArithmetic(int op, llvm::Value* leftValue, llvm::Value* rightValue) {
    const PrimitiveTypeAST::PrimitiveKind leftKind = inferPrimitiveKind(leftValue);
    const PrimitiveTypeAST::PrimitiveKind rightKind = inferPrimitiveKind(rightValue);

    // `fr32 op f32 -> f32` and `fr64 op f64 -> f64` are declared operations,
    // not widenings: neither type holds every value of the other.
    auto isFractionFloatPair = [&](PrimitiveTypeAST::PrimitiveKind fraction, PrimitiveTypeAST::PrimitiveKind number) {
        return (fraction == PrimitiveTypeAST::FRACTIONAL32 && number == PrimitiveTypeAST::FLOAT32)
            || (fraction == PrimitiveTypeAST::FRACTIONAL64 && number == PrimitiveTypeAST::FLOAT64);
    };
    if (op != BinaryExprAST::MODULO && (isFractionFloatPair(leftKind, rightKind) || isFractionFloatPair(rightKind, leftKind))) {
        const PrimitiveTypeAST::PrimitiveKind floatKind = isFloatPrimitiveKind(leftKind) ? leftKind : rightKind;
        llvm::Type* floatType = getLLVMType(floatKind);
        leftValue = castValueToType(leftValue, floatType);
        rightValue = castValueToType(rightValue, floatType);
        if (!leftValue || !rightValue) {
            return logError("Type conversion failed for fraction and float arithmetic");
        }
        llvm::Value* result = createFloatArithmetic(op, leftValue, rightValue);
        setValuePrimitiveKind(result, floatKind);
        return result;
    }

    const std::optional<PrimitiveTypeAST::PrimitiveKind> common = unifyOperandTypes(op, leftValue, rightValue);
    if (!common) {
        return nullptr;
    }
    if (isIntegerPrimitiveKind(*common)) {
        return createCheckedIntegerArithmetic(op, leftValue, rightValue, isUnsignedPrimitiveKind(*common), getIntegerBitWidth(*common));
    }
    if (op != BinaryExprAST::MODULO && isFloatPrimitiveKind(*common)) {
        llvm::Value* result = createFloatArithmetic(op, leftValue, rightValue);
        setValuePrimitiveKind(result, *common);
        return result;
    }
    if (op != BinaryExprAST::MODULO && isFractionalPrimitiveKind(*common)) {
        return createFractionArithmetic(op, leftValue, rightValue);
    }
    return reportNoOperation(op, *common, *common);
}

llvm::Value* CodeGenerator::codegenBitwise(int op, llvm::Value* leftValue, llvm::Value* rightValue) {
    // On bool these are the non-short-circuit logical operators: both sides always run.
    const std::optional<PrimitiveTypeAST::PrimitiveKind> common = unifyOperandTypes(op, leftValue, rightValue);
    if (!common) {
        return nullptr;
    }
    if (!isIntegerPrimitiveKind(*common) && *common != PrimitiveTypeAST::BOOL) {
        return reportNoOperation(op, *common, *common);
    }

    llvm::Value* result = createBitwiseOperation(op, leftValue, rightValue);
    setValuePrimitiveKind(result, *common);
    return result;
}

// Two integers of any types compare exactly. With mixed signedness both are
// extended to one bit more than the wider operand, which holds every value
// of both (`-1 < 200` holds for an i8 and a u8, and for an i64 and a u64).
llvm::Value* CodeGenerator::createExactIntegerComparison(int op, llvm::Value* left, llvm::Value* right,
                                                         PrimitiveTypeAST::PrimitiveKind leftKind,
                                                         PrimitiveTypeAST::PrimitiveKind rightKind) {
    const bool leftUnsigned = isUnsignedPrimitiveKind(leftKind);
    const bool rightUnsigned = isUnsignedPrimitiveKind(rightKind);
    unsigned bits = std::max(left->getType()->getIntegerBitWidth(), right->getType()->getIntegerBitWidth());
    if (leftUnsigned != rightUnsigned) {
        bits += 1;
    }
    llvm::Type* type = llvm::Type::getIntNTy(TheContext, bits);
    left = leftUnsigned ? Builder.CreateZExtOrTrunc(left, type, "cmp.left") : Builder.CreateSExtOrTrunc(left, type, "cmp.left");
    right = rightUnsigned ? Builder.CreateZExtOrTrunc(right, type, "cmp.right") : Builder.CreateSExtOrTrunc(right, type, "cmp.right");
    return createIntegerComparison(op, left, right, leftUnsigned && rightUnsigned);
}

llvm::Value* CodeGenerator::codegenComparison(int op, llvm::Value* leftValue, llvm::Value* rightValue) {
    const PrimitiveTypeAST::PrimitiveKind leftKind = inferPrimitiveKind(leftValue);
    const PrimitiveTypeAST::PrimitiveKind rightKind = inferPrimitiveKind(rightValue);
    if (isIntegerPrimitiveKind(leftKind) && isIntegerPrimitiveKind(rightKind)) {
        return createExactIntegerComparison(op, leftValue, rightValue, leftKind, rightKind);
    }

    const std::optional<PrimitiveTypeAST::PrimitiveKind> common = unifyOperandTypes(op, leftValue, rightValue);
    if (!common) {
        return nullptr;
    }
    if (isFloatPrimitiveKind(*common)) {
        return createFloatComparison(op, leftValue, rightValue);
    }
    if (isFractionalPrimitiveKind(*common)) {
        return createFractionComparison(op, leftValue, rightValue);
    }
    // char is ordered by code point; bool only has == and !=.
    const bool isEquality = op == BinaryExprAST::EQUAL || op == BinaryExprAST::NOT_EQUAL;
    if (*common == PrimitiveTypeAST::CHAR || (*common == PrimitiveTypeAST::BOOL && isEquality)) {
        return createIntegerComparison(op, leftValue, rightValue, true);
    }
    return reportNoOperation(op, *common, *common);
}

llvm::Value* CodeGenerator::visit(BinaryExprAST& node) {
    const int op = node.getOp();
    if (op == BinaryExprAST::LOGICAL_AND || op == BinaryExprAST::LOGICAL_OR) {
        return codegenShortCircuit(node);
    }

    // Literals and operators only: evaluated exactly, now.
    const ConstantResult constant = evaluateConstantExpression(node);
    if (constant.state == ConstantResult::Error) {
        return logError(constant.error.c_str());
    }
    if (constant.state == ConstantResult::Value) {
        return materializeConstantWithDefaultType(constant.value);
    }

    // A constant operand takes its type from the other operand, so that one
    // is generated first; a constant has no side effects to reorder. The
    // shift amount never decides the type of the shifted value, so shifts
    // give their constants the default type.
    const ConstantResult leftConstant = evaluateConstantExpression(*node.getLHS());
    const ConstantResult rightConstant = evaluateConstantExpression(*node.getRHS());
    for (const ConstantResult* operand : {&leftConstant, &rightConstant}) {
        if (operand->state == ConstantResult::Error) {
            return logError(operand->error.c_str());
        }
    }
    const bool isShift = op == BinaryExprAST::SHIFT_LEFT || op == BinaryExprAST::SHIFT_RIGHT;
    llvm::Value* leftValue = nullptr;
    llvm::Value* rightValue = nullptr;
    if (!isShift && leftConstant.state == ConstantResult::Value) {
        rightValue = node.getRHS()->codegen(*this);
        leftValue = rightValue ? materializeConstantOperand(leftConstant.value, inferPrimitiveKind(rightValue)) : nullptr;
    } else if (!isShift && rightConstant.state == ConstantResult::Value) {
        leftValue = node.getLHS()->codegen(*this);
        rightValue = leftValue ? materializeConstantOperand(rightConstant.value, inferPrimitiveKind(leftValue)) : nullptr;
    } else {
        leftValue = node.getLHS()->codegen(*this);
        rightValue = leftValue ? node.getRHS()->codegen(*this) : nullptr;
    }
    if (!leftValue || !rightValue) {
        return nullptr;
    }

    if (isShift) {
        return createCheckedShift(op, leftValue, rightValue);
    }

    switch (op) {
        case BinaryExprAST::PLUS:
        case BinaryExprAST::MINUS:
        case BinaryExprAST::MULTIPLY:
        case BinaryExprAST::DIVIDE:
        case BinaryExprAST::MODULO:
            return codegenArithmetic(op, leftValue, rightValue);

        case BinaryExprAST::BIT_AND:
        case BinaryExprAST::BIT_OR:
        case BinaryExprAST::BIT_XOR:
            return codegenBitwise(op, leftValue, rightValue);

        case BinaryExprAST::LESS_THAN:
        case BinaryExprAST::LESS_EQUAL:
        case BinaryExprAST::GREATER_THAN:
        case BinaryExprAST::GREATER_EQUAL:
        case BinaryExprAST::EQUAL:
        case BinaryExprAST::NOT_EQUAL:
            return codegenComparison(op, leftValue, rightValue);

        default:
            return logError("Invalid binary operator");
    }
}

llvm::Value* CodeGenerator::visit(UnaryExprAST& node) {
    const ConstantResult constant = evaluateConstantExpression(node);
    if (constant.state == ConstantResult::Error) {
        return logError(constant.error.c_str());
    }
    if (constant.state == ConstantResult::Value) {
        return materializeConstantWithDefaultType(constant.value);
    }

    llvm::Value* operandValue = node.getOperand()->codegen(*this);
    if (!operandValue) {
        return nullptr;
    }

    switch (node.getOp()) {
        case UnaryExprAST::BIT_NOT: {
            if (operandValue->getType()->isIntegerTy(1)) {
                return logError("Bitwise NOT (~) requires an integer operand; use '!' to negate a bool");
            }
            if (!isBitwiseIntegerOperand(operandValue)) {
                return logError("Bitwise NOT (~) requires an integer operand");
            }
            llvm::Value* result = Builder.CreateNot(operandValue, "bitnottmp");
            PrimitiveTypeAST::PrimitiveKind operandKind;
            if (getValuePrimitiveKind(operandValue, operandKind)) {
                setValuePrimitiveKind(result, operandKind);
            }
            return result;
        }

        case UnaryExprAST::NEGATE:
            if (operandValue->getType()->isFloatingPointTy()) {
                return Builder.CreateFNeg(operandValue, "fnegtmp");
            }
            if (operandValue->getType()->isIntegerTy()) {
                PrimitiveTypeAST::PrimitiveKind operandKind;
                const bool hasOperandKind = getValuePrimitiveKind(operandValue, operandKind);
                if (hasOperandKind && isIntegerPrimitiveKind(operandKind)) {
                    // -MIN doesn't fit, and neither does the negation of a non-zero unsigned value.
                    const unsigned bits = operandValue->getType()->getIntegerBitWidth();
                    llvm::Value* overflows = isUnsignedPrimitiveKind(operandKind)
                        ? Builder.CreateICmpNE(operandValue, llvm::ConstantInt::get(operandValue->getType(), 0), "neg.ovf")
                        : Builder.CreateICmpEQ(operandValue, llvm::ConstantInt::get(TheContext, llvm::APInt::getSignedMinValue(bits)), "neg.ovf");
                    emitRuntimeCheck(overflows, std::string("Integer overflow in ") + getPrimitiveTypeName(operandKind) + " negation");
                }
                llvm::Value* result = Builder.CreateNeg(operandValue, "negtmp");
                if (hasOperandKind) {
                    setValuePrimitiveKind(result, operandKind);
                }
                return result;
            }
            return logError("Unary negation requires numeric operand");

        case UnaryExprAST::LOGICAL_NOT: {
            llvm::Value* boolValue = castToBoolean(operandValue);
            if (!boolValue) {
                return logError("Logical NOT requires boolean-compatible operand");
            }
            return Builder.CreateNot(boolValue, "nottmp");
        }

        default:
            return logError("Invalid unary operator");
    }
}

llvm::Value* CodeGenerator::visit(VarDeclStmtAST& node) {
    if (!CurrentFunction) {
        return logError("Variable declaration outside of function");
    }

    // Array declaration
    if (const auto* arrTypeAST = dynamic_cast<const ArrayTypeAST*>(node.getType())) {
        llvm::Type* elemLLVMType = getLLVMType(arrTypeAST->getElementType());
        if (!elemLLVMType) return logError("Invalid array element type");

        uint64_t arraySize = 0;
        std::vector<llvm::Value*> initValues;

        if (const auto* literal = dynamic_cast<const ArrayLiteralExprAST*>(node.getInitializer())) {
            arraySize = literal->getElements().size();
            const PrimitiveTypeAST* elementType = getPrimitiveType(arrTypeAST->getElementType());
            if (!elementType) return logError("Invalid array element type");
            for (const auto& elem : literal->getElements()) {
                llvm::Value* val = codegenWithExpectedType(*elem, elementType->getKind());
                if (!val) return nullptr;
                val = convertImplicitly(val, elementType->getKind());
                if (!val) return nullptr;
                initValues.push_back(val);
            }
        } else if (const auto* newExpr = dynamic_cast<const ArrayNewExprAST*>(node.getInitializer())) {
            const auto* sizeInt = dynamic_cast<const IntegerExprAST*>(newExpr->getSize());
            if (!sizeInt) return logError("Array size must be an integer literal");
            arraySize = static_cast<uint64_t>(sizeInt->getValue());
        } else {
            return logError("Array variable requires a literal {} or new[] initializer");
        }

        llvm::ArrayType* arrType = llvm::ArrayType::get(elemLLVMType, arraySize);
        llvm::AllocaInst* arrAlloca = createEntryBlockAlloca(CurrentFunction, arrType, node.getName());

        if (!initValues.empty()) {
            llvm::Value* zero64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(TheContext), 0);
            for (uint64_t i = 0; i < arraySize; i++) {
                llvm::Value* idx64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(TheContext), i);
                llvm::Value* gep = Builder.CreateGEP(arrType, arrAlloca, {zero64, idx64}, "arr.init.ptr");
                Builder.CreateStore(initValues[i], gep);
            }
        } else {
            Builder.CreateStore(llvm::ConstantAggregateZero::get(arrType), arrAlloca);
        }

        setNamedValue(node.getName(), arrAlloca);
        NamedArrayTypes[node.getName()] = arrType;
        if (const auto* primitiveElementType = getPrimitiveType(arrTypeAST->getElementType())) {
            NamedArrayElementKinds[node.getName()] = primitiveElementType->getKind();
        }
        return arrAlloca;
    }

    llvm::Type* variableType = getLLVMType(node.getType());
    if (!variableType || variableType->isVoidTy()) {
        return logError("Invalid variable type");
    }

    llvm::AllocaInst* variableAlloca = createEntryBlockAlloca(CurrentFunction, variableType, node.getName());
    const PrimitiveTypeAST* primitiveType = getPrimitiveType(node.getType());

    llvm::Value* initValue = nullptr;
    if (node.getInitializer()) {
        if (!primitiveType) {
            return logError("Invalid variable type");
        }
        initValue = codegenWithExpectedType(*node.getInitializer(), primitiveType->getKind());
        if (!initValue) {
            return nullptr;
        }
        initValue = convertImplicitly(initValue, primitiveType->getKind());
        if (!initValue) {
            return nullptr;
        }
    } else {
        initValue = llvm::Constant::getNullValue(variableType);
    }

    Builder.CreateStore(initValue, variableAlloca);
    setNamedValue(node.getName(), variableAlloca);
    if (primitiveType) {
        setNamedPrimitiveKind(node.getName(), primitiveType->getKind());
    }
    return initValue;
}

llvm::Value* CodeGenerator::visit(AssignmentStmtAST& node) {
    llvm::AllocaInst* variableAlloca = getNamedValue(node.getName());
    if (!variableAlloca) {
        return logError("Assignment to unknown variable");
    }

    PrimitiveTypeAST::PrimitiveKind variableKind;
    if (!getNamedPrimitiveKind(node.getName(), variableKind)) {
        return logError("Assignment to a variable that is not a primitive value");
    }

    llvm::Value* assignedValue = codegenWithExpectedType(*node.getValue(), variableKind);
    if (!assignedValue) {
        return nullptr;
    }

    assignedValue = convertImplicitly(assignedValue, variableKind);
    if (!assignedValue) {
        return nullptr;
    }

    Builder.CreateStore(assignedValue, variableAlloca);
    return assignedValue;
}

llvm::Value* CodeGenerator::visit(BlockStmtAST& node) {
    llvm::Value* lastValue = llvm::ConstantInt::getTrue(TheContext); // an empty block succeeds
    for (const auto& statement : node.getStatements()) {
        lastValue = statement->codegen(*this);
        if (!lastValue && !isCurrentBlockTerminated()) {
            return nullptr;
        }
        if (isCurrentBlockTerminated()) {
            break;
        }
    }

    return lastValue;
}

llvm::Value* CodeGenerator::visit(PrintStmtAST& node) {
    llvm::Value* value = node.getValue()->codegen(*this);
    if (!value) {
        return nullptr;
    }

    llvm::FunctionCallee printfFunction = getPrintfFunction();
    llvm::Type* type = value->getType();
    PrimitiveTypeAST::PrimitiveKind primitiveKind;
    const bool hasPrimitiveKind = getValuePrimitiveKind(value, primitiveKind);

    // Guard: arrays cannot be printed directly
    if (type->isArrayTy()) {
        return logError("Defaultlogger.logln does not support array values directly; print individual elements with array[i]");
    }

    if (hasPrimitiveKind && isFractionalPrimitiveKind(primitiveKind)) {
        llvm::Value* numerator = nullptr;
        llvm::Value* denominator = nullptr;
        if (!decomposeFractionValue(value, primitiveKind, numerator, denominator)) {
            return logError("Could not print fractional value");
        }

        if (primitiveKind == PrimitiveTypeAST::FRACTIONAL32) {
            llvm::Value* format = Builder.CreateGlobalString("%d/%d\n");
            llvm::Value* widenedNum = Builder.CreateSExt(numerator, llvm::Type::getInt32Ty(TheContext), "fr32_num_i32");
            llvm::Value* widenedDen = Builder.CreateSExt(denominator, llvm::Type::getInt32Ty(TheContext), "fr32_den_i32");
            return Builder.CreateCall(printfFunction, {format, widenedNum, widenedDen}, "printfr32");
        }

        llvm::Value* format = Builder.CreateGlobalString("%d/%d\n");
        return Builder.CreateCall(printfFunction, {format, numerator, denominator}, "printfr64");
    }

    if (hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::STR) {
        llvm::Value* format = Builder.CreateGlobalString("%s\n");
        return Builder.CreateCall(printfFunction, {format, value}, "printstr");
    }

    if (type->isIntegerTy(32)) {
        const bool isUnsigned = hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::UINT32;
        llvm::Value* format = Builder.CreateGlobalString(isUnsigned ? "%u\n" : "%d\n");
        return Builder.CreateCall(printfFunction, {format, value}, "printi32");
    }

    if (type->isDoubleTy()) {
        llvm::Value* format = Builder.CreateGlobalString("%f\n");
        return Builder.CreateCall(printfFunction, {format, value}, "printf64");
    }

    if (type->isFloatTy()) {
        llvm::Value* format = Builder.CreateGlobalString("%f\n");
        llvm::Value* widened = Builder.CreateFPExt(value, llvm::Type::getDoubleTy(TheContext), "f32todouble");
        return Builder.CreateCall(printfFunction, {format, widened}, "printf32");
    }

    if (type->isIntegerTy(1)) {
        llvm::Value* trueString = Builder.CreateGlobalString("true");
        llvm::Value* falseString = Builder.CreateGlobalString("false");
        llvm::Value* selected = Builder.CreateSelect(value, trueString, falseString, "boolstr");
        llvm::Value* format = Builder.CreateGlobalString("%s\n");
        return Builder.CreateCall(printfFunction, {format, selected}, "printbool");
    }

    if (type->isIntegerTy(8)) {
        if (hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::CHAR) {
            llvm::Value* format = Builder.CreateGlobalString("%c\n");
            llvm::Value* widened = Builder.CreateSExt(value, llvm::Type::getInt32Ty(TheContext), "char_to_i32");
            return Builder.CreateCall(printfFunction, {format, widened}, "printchar");
        }

        const bool isUnsigned = hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::UINT8;
        llvm::Value* widened = isUnsigned
            ? Builder.CreateZExt(value, llvm::Type::getInt32Ty(TheContext), "u8_to_i32")
            : Builder.CreateSExt(value, llvm::Type::getInt32Ty(TheContext), "i8_to_i32");
        llvm::Value* format = Builder.CreateGlobalString(isUnsigned ? "%u\n" : "%d\n");
        return Builder.CreateCall(printfFunction, {format, widened}, "printi8");
    }

    if (type->isIntegerTy(16)) {
        const bool isUnsigned = hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::UINT16;
        llvm::Value* widened = isUnsigned
            ? Builder.CreateZExt(value, llvm::Type::getInt32Ty(TheContext), "u16_to_i32")
            : Builder.CreateSExt(value, llvm::Type::getInt32Ty(TheContext), "i16_to_i32");
        llvm::Value* format = Builder.CreateGlobalString(isUnsigned ? "%u\n" : "%d\n");
        return Builder.CreateCall(printfFunction, {format, widened}, "printi16");
    }

    if (type->isIntegerTy(64)) {
        const bool isUnsigned = hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::UINT64;
        llvm::Value* format = Builder.CreateGlobalString(isUnsigned ? "%llu\n" : "%lld\n");
        return Builder.CreateCall(printfFunction, {format, value}, "printi64");
    }

    return logError("Defaultlogger.log only supports primitive scalar values");
}

llvm::Value* CodeGenerator::visit(IfStmtAST& node) {
    if (!CurrentFunction) {
        return logError("If statement outside of function");
    }

    llvm::Value* conditionValue = node.getCondition()->codegen(*this);
    if (!conditionValue) {
        return nullptr;
    }

    conditionValue = castToBoolean(conditionValue);
    if (!conditionValue) {
        return logError("If condition is not boolean-compatible");
    }

    llvm::Function* function = Builder.GetInsertBlock()->getParent();

    llvm::BasicBlock* thenBlock = llvm::BasicBlock::Create(TheContext, "then", function);
    llvm::BasicBlock* elseBlock = node.getElseStmt() ? llvm::BasicBlock::Create(TheContext, "else", function) : nullptr;
    llvm::BasicBlock* mergeBlock = llvm::BasicBlock::Create(TheContext, "ifcont", function);

    Builder.CreateCondBr(conditionValue, thenBlock, elseBlock ? elseBlock : mergeBlock);

    Builder.SetInsertPoint(thenBlock);
    if (!node.getThenStmt()->codegen(*this) && !isCurrentBlockTerminated()) {
        return nullptr;
    }
    if (!isCurrentBlockTerminated()) {
        Builder.CreateBr(mergeBlock);
    }

    if (node.getElseStmt()) {
        Builder.SetInsertPoint(elseBlock);
        if (!node.getElseStmt()->codegen(*this) && !isCurrentBlockTerminated()) {
            return nullptr;
        }
        if (!isCurrentBlockTerminated()) {
            Builder.CreateBr(mergeBlock);
        }
    }

    Builder.SetInsertPoint(mergeBlock);

    return llvm::ConstantInt::getTrue(TheContext);
}

llvm::Value* CodeGenerator::codegenCondition(ExprAST& condition, const char* context) {
    llvm::Value* conditionValue = condition.codegen(*this);
    if (!conditionValue) {
        return nullptr;
    }

    conditionValue = castToBoolean(conditionValue);
    if (!conditionValue) {
        const std::string message = std::string(context) + " condition is not boolean-compatible";
        return logError(message.c_str());
    }
    return conditionValue;
}

bool CodeGenerator::codegenLoopBody(StmtAST& body, llvm::BasicBlock* breakBlock, llvm::BasicBlock* continueBlock) {
    ScopedPush<JumpTargets> targets(JumpTargetStack, JumpTargets{breakBlock, continueBlock});
    return body.codegen(*this) || isCurrentBlockTerminated();
}

llvm::Value* CodeGenerator::visit(WhileStmtAST& node) {
    if (!CurrentFunction) {
        return logError("While statement outside of function");
    }

    llvm::BasicBlock* conditionBlock = llvm::BasicBlock::Create(TheContext, "while.cond", CurrentFunction);
    llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(TheContext, "while.body", CurrentFunction);
    llvm::BasicBlock* exitBlock = llvm::BasicBlock::Create(TheContext, "while.end", CurrentFunction);

    Builder.CreateBr(conditionBlock);

    Builder.SetInsertPoint(conditionBlock);
    llvm::Value* conditionValue = codegenCondition(*node.getCondition(), "While");
    if (!conditionValue) {
        return nullptr;
    }
    Builder.CreateCondBr(conditionValue, bodyBlock, exitBlock);

    Builder.SetInsertPoint(bodyBlock);
    if (!codegenLoopBody(*node.getBody(), exitBlock, conditionBlock)) {
        return nullptr;
    }
    if (!isCurrentBlockTerminated()) {
        Builder.CreateBr(conditionBlock);
    }

    Builder.SetInsertPoint(exitBlock);

    return llvm::ConstantInt::getTrue(TheContext);
}

llvm::Value* CodeGenerator::visit(DoWhileStmtAST& node) {
    if (!CurrentFunction) {
        return logError("Do-while statement outside of function");
    }

    llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(TheContext, "do.body", CurrentFunction);
    llvm::BasicBlock* conditionBlock = llvm::BasicBlock::Create(TheContext, "do.cond", CurrentFunction);
    llvm::BasicBlock* exitBlock = llvm::BasicBlock::Create(TheContext, "do.end", CurrentFunction);

    Builder.CreateBr(bodyBlock);

    Builder.SetInsertPoint(bodyBlock);
    if (!codegenLoopBody(*node.getBody(), exitBlock, conditionBlock)) {
        return nullptr;
    }
    if (!isCurrentBlockTerminated()) {
        Builder.CreateBr(conditionBlock);
    }

    Builder.SetInsertPoint(conditionBlock);
    llvm::Value* conditionValue = codegenCondition(*node.getCondition(), "Do-while");
    if (!conditionValue) {
        return nullptr;
    }
    Builder.CreateCondBr(conditionValue, bodyBlock, exitBlock);

    Builder.SetInsertPoint(exitBlock);

    return llvm::ConstantInt::getTrue(TheContext);
}

llvm::Value* CodeGenerator::visit(ForStmtAST& node) {
    if (!CurrentFunction) {
        return logError("For statement outside of function");
    }

    // A variable declared in the initializer (or the body) is only visible
    // inside the loop.
    VariableScopeGuard scope(*this);

    if (node.getInit() && !node.getInit()->codegen(*this)) {
        return nullptr;
    }

    llvm::BasicBlock* conditionBlock = llvm::BasicBlock::Create(TheContext, "for.cond", CurrentFunction);
    llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(TheContext, "for.body", CurrentFunction);
    llvm::BasicBlock* stepBlock = llvm::BasicBlock::Create(TheContext, "for.step", CurrentFunction);
    llvm::BasicBlock* exitBlock = llvm::BasicBlock::Create(TheContext, "for.end", CurrentFunction);

    Builder.CreateBr(conditionBlock);

    Builder.SetInsertPoint(conditionBlock);
    if (node.getCondition()) {
        llvm::Value* conditionValue = codegenCondition(*node.getCondition(), "For");
        if (!conditionValue) {
            return nullptr;
        }
        Builder.CreateCondBr(conditionValue, bodyBlock, exitBlock);
    } else {
        Builder.CreateBr(bodyBlock);
    }

    Builder.SetInsertPoint(bodyBlock);
    if (!codegenLoopBody(*node.getBody(), exitBlock, stepBlock)) {
        return nullptr;
    }
    if (!isCurrentBlockTerminated()) {
        Builder.CreateBr(stepBlock);
    }

    Builder.SetInsertPoint(stepBlock);
    if (node.getUpdate() && !node.getUpdate()->codegen(*this)) {
        return nullptr;
    }
    Builder.CreateBr(conditionBlock);

    Builder.SetInsertPoint(exitBlock);

    return llvm::ConstantInt::getTrue(TheContext);
}

// Emits a loop that counts a hidden counter from `start` to `end` (excluding
// `end`, or including it when `inclusive`; zero passes when `start` is past
// `end`). Each pass stores `valueAt(counter)` into the loop variable `name`, so
// assigning to the variable in the body does not change which values come
// next. The exit test runs before the increment (`c + 1 == end`, or
// `c == end` when inclusive), so a counter ending at its type's maximum value
// never overflows. `start` and `end` must have the same integer type.
llvm::Value* CodeGenerator::codegenCountingLoop(const std::string& name,
                                                llvm::Type* variableType,
                                                PrimitiveTypeAST::PrimitiveKind variableKind,
                                                llvm::Value* start,
                                                llvm::Value* end,
                                                bool inclusive,
                                                bool isUnsigned,
                                                const std::function<llvm::Value*(llvm::Value*)>& valueAt,
                                                StmtAST& body) {
    llvm::Type* counterType = start->getType();

    VariableScopeGuard scope(*this);

    llvm::AllocaInst* counterAlloca = createEntryBlockAlloca(CurrentFunction, counterType, name + ".counter");
    llvm::AllocaInst* variableAlloca = createEntryBlockAlloca(CurrentFunction, variableType, name);
    Builder.CreateStore(start, counterAlloca);

    llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(TheContext, "loop.body", CurrentFunction);
    llvm::BasicBlock* stepBlock = llvm::BasicBlock::Create(TheContext, "loop.step", CurrentFunction);
    llvm::BasicBlock* exitBlock = llvm::BasicBlock::Create(TheContext, "loop.end", CurrentFunction);

    llvm::CmpInst::Predicate emptyPredicate;
    if (inclusive) {
        emptyPredicate = isUnsigned ? llvm::CmpInst::ICMP_UGT : llvm::CmpInst::ICMP_SGT;
    } else {
        emptyPredicate = isUnsigned ? llvm::CmpInst::ICMP_UGE : llvm::CmpInst::ICMP_SGE;
    }
    llvm::Value* isEmpty = Builder.CreateICmp(emptyPredicate, start, end, "loop.empty");
    Builder.CreateCondBr(isEmpty, exitBlock, bodyBlock);

    Builder.SetInsertPoint(bodyBlock);
    llvm::Value* currentCounter = Builder.CreateLoad(counterType, counterAlloca, name + ".cur");
    llvm::Value* currentValue = valueAt(currentCounter);
    if (!currentValue) {
        return nullptr;
    }
    Builder.CreateStore(currentValue, variableAlloca);
    setNamedValue(name, variableAlloca);
    setNamedPrimitiveKind(name, variableKind);
    if (!codegenLoopBody(body, exitBlock, stepBlock)) {
        return nullptr;
    }
    if (!isCurrentBlockTerminated()) {
        Builder.CreateBr(stepBlock);
    }

    Builder.SetInsertPoint(stepBlock);
    llvm::Value* counterValue = Builder.CreateLoad(counterType, counterAlloca, name + ".counter.val");
    llvm::Value* nextValue = Builder.CreateAdd(counterValue, llvm::ConstantInt::get(counterType, 1), name + ".next");
    Builder.CreateStore(nextValue, counterAlloca);
    llvm::Value* isLast = inclusive
        ? Builder.CreateICmpEQ(counterValue, end, "loop.last")
        : Builder.CreateICmpEQ(nextValue, end, "loop.last");
    Builder.CreateCondBr(isLast, exitBlock, bodyBlock);

    Builder.SetInsertPoint(exitBlock);

    return llvm::ConstantInt::getTrue(TheContext);
}

// Lowers `for (T i : a..b)` to a counting loop over `T` itself.
llvm::Value* CodeGenerator::visit(RangeForStmtAST& node) {
    if (!CurrentFunction) {
        return logError("Range for statement outside of function");
    }

    const PrimitiveTypeAST* primitiveType = getPrimitiveType(node.getType());
    if (!primitiveType || !isIntegerPrimitiveKind(primitiveType->getKind())) {
        return logError("Range loop variable must have an integer type");
    }
    const PrimitiveTypeAST::PrimitiveKind kind = primitiveType->getKind();
    const bool isUnsigned = isUnsignedPrimitiveKind(kind);
    llvm::Type* counterType = getLLVMType(node.getType());

    // Both bounds are evaluated once, before the loop variable is in scope.
    auto codegenBound = [&](ExprAST& bound) -> llvm::Value* {
        llvm::Value* value = codegenWithExpectedType(bound, kind);
        if (!value) {
            return nullptr;
        }

        PrimitiveTypeAST::PrimitiveKind boundKind;
        const bool hasBoundKind = getValuePrimitiveKind(value, boundKind);
        if ((hasBoundKind && !isIntegerPrimitiveKind(boundKind))
            || !value->getType()->isIntegerTy() || value->getType()->isIntegerTy(1)) {
            return logError("Range bounds must be integers");
        }
        return convertImplicitly(value, kind);
    };

    llvm::Value* startValue = codegenBound(*node.getStart());
    if (!startValue) {
        return nullptr;
    }
    llvm::Value* endValue = codegenBound(*node.getEnd());
    if (!endValue) {
        return nullptr;
    }

    return codegenCountingLoop(node.getName(), counterType, kind, startValue, endValue, node.isInclusive(), isUnsigned,
                               [](llvm::Value* counter) { return counter; }, *node.getBody());
}

// Lowers `for (T x : xs)` to a counting loop over the indices of an array, or
// of a `str` (one `char` per byte until `char` becomes a Unicode scalar value).
llvm::Value* CodeGenerator::visit(ForEachStmtAST& node) {
    if (!CurrentFunction) {
        return logError("For-each statement outside of function");
    }

    const PrimitiveTypeAST* primitiveType = getPrimitiveType(node.getType());
    if (!primitiveType || primitiveType->getKind() == PrimitiveTypeAST::VOID) {
        return logError("For-each loop variable must have a non-array, non-void type");
    }
    const PrimitiveTypeAST::PrimitiveKind kind = primitiveType->getKind();
    llvm::Type* variableType = getLLVMType(node.getType());
    llvm::Type* indexType = llvm::Type::getInt64Ty(TheContext);
    llvm::Value* zero = llvm::ConstantInt::get(indexType, 0);

    // Converts one element to the loop variable's type, like a declaration does.
    auto convertElement = [&](llvm::Value* element, PrimitiveTypeAST::PrimitiveKind elementKind) -> llvm::Value* {
        setValuePrimitiveKind(element, elementKind);
        return convertImplicitly(element, kind);
    };

    // An array variable: its length is known at compile time.
    if (const auto* identifier = dynamic_cast<const IdentifierExprAST*>(node.getIterable())) {
        llvm::AllocaInst* arrayAlloca = getNamedValue(identifier->getName());
        auto arrayTypeIt = NamedArrayTypes.find(identifier->getName());
        auto elementKindIt = NamedArrayElementKinds.find(identifier->getName());
        if (arrayAlloca && arrayTypeIt != NamedArrayTypes.end() && elementKindIt != NamedArrayElementKinds.end()
            && arrayAlloca->getAllocatedType() == arrayTypeIt->second) {
            llvm::ArrayType* arrayType = arrayTypeIt->second;
            const PrimitiveTypeAST::PrimitiveKind elementKind = elementKindIt->second;
            llvm::Value* length = llvm::ConstantInt::get(indexType, arrayType->getNumElements());
            auto elementAt = [&](llvm::Value* index) -> llvm::Value* {
                llvm::Value* elementPtr = Builder.CreateGEP(arrayType, arrayAlloca, {zero, index}, "foreach.elem.ptr");
                llvm::Value* element = Builder.CreateLoad(arrayType->getElementType(), elementPtr, "foreach.elem");
                return convertElement(element, elementKind);
            };
            return codegenCountingLoop(node.getName(), variableType, kind, zero, length, false, true,
                                       elementAt, *node.getBody());
        }
    }

    // A str: evaluated once, then indexed byte by byte up to its length.
    llvm::Value* iterable = node.getIterable()->codegen(*this);
    if (!iterable) {
        return nullptr;
    }
    PrimitiveTypeAST::PrimitiveKind iterableKind;
    if (!getValuePrimitiveKind(iterable, iterableKind) || iterableKind != PrimitiveTypeAST::STR) {
        return logError("For-each loop needs an array variable or a str");
    }

    llvm::Type* charType = llvm::Type::getInt8Ty(TheContext);
    llvm::Value* length = Builder.CreateCall(getStrlenFunction(), {iterable}, "foreach.len");
    auto charAt = [&](llvm::Value* index) -> llvm::Value* {
        llvm::Value* charPtr = Builder.CreateGEP(charType, iterable, index, "foreach.char.ptr");
        llvm::Value* character = Builder.CreateLoad(charType, charPtr, "foreach.char");
        return convertElement(character, PrimitiveTypeAST::CHAR);
    };
    return codegenCountingLoop(node.getName(), variableType, kind, zero, length, false, true,
                               charAt, *node.getBody());
}

llvm::Value* CodeGenerator::visit(SwitchStmtAST& node) {
    if (!CurrentFunction) {
        return logError("Switch statement outside of function");
    }

    llvm::Value* subject = node.getSubject()->codegen(*this);
    if (!subject) {
        return nullptr;
    }

    PrimitiveTypeAST::PrimitiveKind subjectKind;
    const bool isStrSwitch = getValuePrimitiveKind(subject, subjectKind) && subjectKind == PrimitiveTypeAST::STR;
    llvm::Type* subjectType = subject->getType();
    const bool isIntegerSwitch = !isStrSwitch && subjectType->isIntegerTy() && !subjectType->isIntegerTy(1);
    if (!isStrSwitch && !isIntegerSwitch) {
        return logError("Switch value must be an integer, char or str");
    }

    const auto& sections = node.getSections();
    std::vector<llvm::BasicBlock*> sectionBlocks;
    llvm::BasicBlock* defaultBlock = nullptr;
    for (const auto& section : sections) {
        sectionBlocks.push_back(llvm::BasicBlock::Create(TheContext, section.isDefault ? "switch.default" : "switch.case", CurrentFunction));
        if (section.isDefault) {
            defaultBlock = sectionBlocks.back();
        }
    }
    llvm::BasicBlock* endBlock = llvm::BasicBlock::Create(TheContext, "switch.end", CurrentFunction);
    if (!defaultBlock) {
        defaultBlock = endBlock;
    }

    // Dispatch to the section of the matching label.
    if (isIntegerSwitch) {
        std::vector<std::pair<llvm::ConstantInt*, llvm::BasicBlock*>> cases;
        std::set<uint64_t> seenLabels;
        for (size_t i = 0; i < sections.size(); i++) {
            for (const auto& label : sections[i].labels) {
                llvm::Value* labelValue = codegenWithExpectedType(*label, inferPrimitiveKind(subject));
                if (!labelValue) {
                    return nullptr;
                }
                if (!labelValue->getType()->isIntegerTy() || labelValue->getType()->isIntegerTy(1)) {
                    return logError("Case label of an integer or char switch must be an integer or char constant");
                }
                llvm::Value* converted = convertImplicitly(labelValue, inferPrimitiveKind(subject));
                if (!converted) {
                    return nullptr;
                }
                auto* constant = llvm::dyn_cast<llvm::ConstantInt>(converted);
                if (!constant) {
                    return logError("Case label must be a constant");
                }
                if (!seenLabels.insert(constant->getZExtValue()).second) {
                    return logError("Duplicate case label in switch");
                }
                cases.emplace_back(constant, sectionBlocks[i]);
            }
        }

        llvm::SwitchInst* switchInst = Builder.CreateSwitch(subject, defaultBlock, cases.size());
        for (const auto& [constant, block] : cases) {
            switchInst->addCase(constant, block);
        }
    } else {
        std::set<std::string> seenLabels;
        for (const auto& section : sections) {
            for (const auto& label : section.labels) {
                const auto* strLabel = dynamic_cast<const StrExprAST*>(label.get());
                if (!strLabel) {
                    return logError("Case label of a str switch must be a string literal");
                }
                if (!seenLabels.insert(strLabel->getValue()).second) {
                    return logError("Duplicate case label in switch");
                }
            }
        }

        // Compare against each label in order; the first match wins.
        llvm::FunctionCallee strcmpFunction = getStrcmpFunction();
        llvm::Value* zero = llvm::ConstantInt::get(llvm::Type::getInt32Ty(TheContext), 0);
        for (size_t i = 0; i < sections.size(); i++) {
            for (const auto& label : sections[i].labels) {
                llvm::Value* labelValue = label->codegen(*this);
                if (!labelValue) {
                    return nullptr;
                }
                llvm::Value* comparison = Builder.CreateCall(strcmpFunction, {subject, labelValue}, "switch.strcmp");
                llvm::Value* matches = Builder.CreateICmpEQ(comparison, zero, "switch.streq");
                llvm::BasicBlock* nextTest = llvm::BasicBlock::Create(TheContext, "switch.next", CurrentFunction);
                Builder.CreateCondBr(matches, sectionBlocks[i], nextTest);
                Builder.SetInsertPoint(nextTest);
            }
        }
        Builder.CreateBr(defaultBlock);
    }

    // Emit the sections in source order; one without `break` falls through.
    ScopedPush<JumpTargets> targets(JumpTargetStack, JumpTargets{endBlock, nullptr});
    for (size_t i = 0; i < sections.size(); i++) {
        Builder.SetInsertPoint(sectionBlocks[i]);
        for (const auto& statement : sections[i].statements) {
            if (!statement->codegen(*this) && !isCurrentBlockTerminated()) {
                return nullptr;
            }
            if (isCurrentBlockTerminated()) {
                break;
            }
        }
        if (!isCurrentBlockTerminated()) {
            Builder.CreateBr(i + 1 < sections.size() ? sectionBlocks[i + 1] : endBlock);
        }
    }

    Builder.SetInsertPoint(endBlock);

    return llvm::ConstantInt::getTrue(TheContext);
}

llvm::Value* CodeGenerator::visit(BreakStmtAST&) {
    if (JumpTargetStack.empty()) {
        return logError("'break' outside of a loop or switch");
    }
    return Builder.CreateBr(JumpTargetStack.back().breakBlock);
}

llvm::Value* CodeGenerator::visit(ContinueStmtAST&) {
    for (auto it = JumpTargetStack.rbegin(); it != JumpTargetStack.rend(); ++it) {
        if (it->continueBlock) {
            return Builder.CreateBr(it->continueBlock);
        }
    }
    return logError("'continue' outside of a loop");
}

llvm::Value* CodeGenerator::visit(MethodImplAST& node) {
    llvm::Type* returnType = getLLVMType(node.getReturnType());
    if (!returnType) {
        return logError("Unknown method return type");
    }

    std::vector<llvm::Type*> parameterTypes;
    parameterTypes.reserve(node.getParams().size());
    for (const auto& parameter : node.getParams()) {
        llvm::Type* parameterType = getLLVMType(parameter->getType());
        if (!parameterType || parameterType->isVoidTy()) {
            return logError("Invalid method parameter type");
        }
        parameterTypes.push_back(parameterType);
    }

    std::string functionName;
    if (CurrentClassIsApplication && node.getName() == "main") {
        functionName = "System.Application.main";
    } else if (!CurrentClassName.empty()) {
        functionName = CurrentClassName + "." + node.getName();
    } else {
        functionName = node.getName();
    }

    llvm::FunctionType* functionType = llvm::FunctionType::get(returnType, parameterTypes, false);
    llvm::Function* function = llvm::Function::Create(functionType, llvm::Function::ExternalLinkage, functionName, TheModule.get());

    llvm::BasicBlock* entryBlock = llvm::BasicBlock::Create(TheContext, "entry", function);
    Builder.SetInsertPoint(entryBlock);

    std::map<std::string, llvm::AllocaInst*> previousNamedValues = NamedValues;
    std::map<std::string, PrimitiveTypeAST::PrimitiveKind> previousNamedPrimitiveKinds = NamedPrimitiveKinds;
    std::map<std::string, PrimitiveTypeAST::PrimitiveKind> previousNamedArrayElementKinds = NamedArrayElementKinds;
    std::map<std::string, llvm::ArrayType*> previousNamedArrayTypes = NamedArrayTypes;
    llvm::Function* previousFunction = CurrentFunction;
    CurrentFunction = function;
    NamedValues.clear();
    NamedPrimitiveKinds.clear();
    NamedArrayElementKinds.clear();
    NamedArrayTypes.clear();

    auto argumentIterator = function->arg_begin();
    for (const auto& parameter : node.getParams()) {
        argumentIterator->setName(parameter->getName());
        llvm::AllocaInst* parameterAlloca = createEntryBlockAlloca(function, argumentIterator->getType(), parameter->getName());
        Builder.CreateStore(argumentIterator, parameterAlloca);
        setNamedValue(parameter->getName(), parameterAlloca);
        const PrimitiveTypeAST* parameterPrimitiveType = getPrimitiveType(parameter->getType());
        if (parameterPrimitiveType) {
            setNamedPrimitiveKind(parameter->getName(), parameterPrimitiveType->getKind());
        }
        ++argumentIterator;
    }

    for (const auto& statement : node.getBody()) {
        if (!statement->codegen(*this) && !isCurrentBlockTerminated()) {
            function->eraseFromParent();
            NamedValues = previousNamedValues;
            NamedPrimitiveKinds = previousNamedPrimitiveKinds;
            NamedArrayElementKinds = previousNamedArrayElementKinds;
            NamedArrayTypes = previousNamedArrayTypes;
            CurrentFunction = previousFunction;
            return nullptr;
        }

        if (isCurrentBlockTerminated()) {
            break;
        }
    }

    if (!isCurrentBlockTerminated()) {
        if (returnType->isVoidTy()) {
            Builder.CreateRetVoid();
        } else {
            Builder.CreateRet(llvm::Constant::getNullValue(returnType));
        }
    }

    if (llvm::verifyFunction(*function, &llvm::errs())) {
        function->eraseFromParent();
        NamedValues = previousNamedValues;
        NamedPrimitiveKinds = previousNamedPrimitiveKinds;
        NamedArrayElementKinds = previousNamedArrayElementKinds;
        NamedArrayTypes = previousNamedArrayTypes;
        CurrentFunction = previousFunction;
        return logError("Function verification failed");
    }

    NamedValues = previousNamedValues;
    NamedPrimitiveKinds = previousNamedPrimitiveKinds;
    NamedArrayElementKinds = previousNamedArrayElementKinds;
    NamedArrayTypes = previousNamedArrayTypes;
    CurrentFunction = previousFunction;
    return function;
}

// Array visitor implementations

llvm::Value* CodeGenerator::visit(ArrayLiteralExprAST& node) {
    return logError("Array literal can only be used as a direct initializer in a variable declaration");
}

llvm::Value* CodeGenerator::visit(ArrayNewExprAST& node) {
    return logError("new[] expression can only be used as a direct initializer in a variable declaration");
}

llvm::Value* CodeGenerator::visit(IndexExprAST& node) {
    llvm::AllocaInst* arrAlloca = getNamedValue(node.getName());
    if (!arrAlloca) return logError("Unknown array variable in index expression");

    auto it = NamedArrayTypes.find(node.getName());
    if (it == NamedArrayTypes.end()) return logError("Variable is not an array");
    llvm::ArrayType* arrType = it->second;

    const uint64_t arraySize = arrType->getNumElements();
    if (arraySize == 0) {
        return logError("Array index is out of bounds: cannot index into a zero-length array");
    }

    if (const std::optional<uint64_t> staticIndex = getStaticIntegerIndex(node.getIndex())) {
        if (*staticIndex >= arraySize) {
            return logError("Array index is out of bounds for a compile-time known array size");
        }
    }

    llvm::Value* idxVal = node.getIndex()->codegen(*this);
    if (!idxVal) return nullptr;
    idxVal = castValueToType(idxVal, llvm::Type::getInt64Ty(TheContext));

    llvm::Value* zero64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(TheContext), 0);
    llvm::Value* gep = Builder.CreateGEP(arrType, arrAlloca, {zero64, idxVal}, "arr.idx.ptr");
    llvm::Value* loaded = Builder.CreateLoad(arrType->getElementType(), gep, "arr.idx.val");

    // Propagate element primitive kind so print/cast paths work correctly
    auto elemKindIt = NamedArrayElementKinds.find(node.getName());
    if (elemKindIt != NamedArrayElementKinds.end()) {
        setValuePrimitiveKind(loaded, elemKindIt->second);
    } else if (arrType->getElementType()->isIntegerTy()) {
        const unsigned bits = arrType->getElementType()->getIntegerBitWidth();
        setValuePrimitiveKind(loaded, getIntegerPrimitiveKind(bits, false));
    }
    return loaded;
}

llvm::Value* CodeGenerator::visit(IndexAssignStmtAST& node) {
    llvm::AllocaInst* arrAlloca = getNamedValue(node.getName());
    if (!arrAlloca) return logError("Unknown array variable in index assignment");

    auto it = NamedArrayTypes.find(node.getName());
    if (it == NamedArrayTypes.end()) return logError("Variable is not an array");
    llvm::ArrayType* arrType = it->second;

    const uint64_t arraySize = arrType->getNumElements();
    if (arraySize == 0) {
        return logError("Array index assignment is out of bounds: cannot write into a zero-length array");
    }

    if (const std::optional<uint64_t> staticIndex = getStaticIntegerIndex(node.getIndex())) {
        if (*staticIndex >= arraySize) {
            return logError("Array index assignment is out of bounds for a compile-time known array size");
        }
    }

    llvm::Value* idxVal = node.getIndex()->codegen(*this);
    if (!idxVal) return nullptr;
    idxVal = castValueToType(idxVal, llvm::Type::getInt64Ty(TheContext));

    auto elementKindIt = NamedArrayElementKinds.find(node.getName());
    if (elementKindIt == NamedArrayElementKinds.end()) return logError("Array element type is unknown");

    llvm::Value* val = codegenWithExpectedType(*node.getValue(), elementKindIt->second);
    if (!val) return nullptr;
    val = convertImplicitly(val, elementKindIt->second);
    if (!val) return nullptr;

    llvm::Value* zero64 = llvm::ConstantInt::get(llvm::Type::getInt64Ty(TheContext), 0);
    llvm::Value* gep = Builder.CreateGEP(arrType, arrAlloca, {zero64, idxVal}, "arr.idx.ptr");
    Builder.CreateStore(val, gep);
    return val;
}

llvm::Value* CodeGenerator::visit(ClassAST& node) {
    llvm::Value* lastMethod = nullptr;

    const std::string previousClassName = CurrentClassName;
    const bool previousClassIsApplication = CurrentClassIsApplication;

    CurrentClassName = node.getName();
    CurrentClassIsApplication = std::find(node.getBlueprintNames().begin(), node.getBlueprintNames().end(), "Application") != node.getBlueprintNames().end();

    for (const auto& method : node.getMethodImpls()) {
        lastMethod = method->codegen(*this);
        if (!lastMethod) {
            CurrentClassName = previousClassName;
            CurrentClassIsApplication = previousClassIsApplication;
            return nullptr;
        }
    }

    CurrentClassName = previousClassName;
    CurrentClassIsApplication = previousClassIsApplication;
    return lastMethod;
}
