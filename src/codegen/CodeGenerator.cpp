#include <llvm/ADT/DepthFirstIterator.h>
#include <llvm/IR/CFG.h>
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
#include "DefiniteAssignment.hpp"
#include "../lexer/utf8.hpp"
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

// Whether control can reach `block` from its function's entry block. Blocks
// after statements that return on every path are not.
bool isReachableFromEntry(llvm::BasicBlock* block) {
    for (llvm::BasicBlock* reached : llvm::depth_first(&block->getParent()->getEntryBlock())) {
        if (reached == block) {
            return true;
        }
    }
    return false;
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

// Sets a variable for the lifetime of the guard and restores its old value.
template <typename T>
class ScopedValue {
public:
    ScopedValue(T& target, T value) : variable(target), previous(std::move(target)) { variable = std::move(value); }
    ~ScopedValue() { variable = std::move(previous); }
    ScopedValue(const ScopedValue&) = delete;
    ScopedValue& operator=(const ScopedValue&) = delete;

private:
    T& variable;
    T previous;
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

} // namespace

namespace {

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
    // With `startEmpty`, no variable is visible until the guard ends: a
    // function body starts with none of the enclosing ones.
    explicit VariableScopeGuard(CodeGenerator& generator, bool startEmpty = false)
        : generator(generator),
          startEmpty(startEmpty),
          namedValues(generator.NamedValues),
          namedPrimitiveKinds(generator.NamedPrimitiveKinds),
          namedArrayElementKinds(generator.NamedArrayElementKinds),
          namedArrayTypes(generator.NamedArrayTypes),
          namedRuntimeArrayElementKinds(generator.NamedRuntimeArrayElementKinds),
          namedClasses(generator.NamedClasses),
          namedNullableTypes(generator.NamedNullableTypes),
          narrowedVariables(generator.NarrowedVariables) {
        if (startEmpty) {
            generator.NamedNullableTypes.clear();
            generator.NarrowedVariables.clear();
            generator.NamedValues.clear();
            generator.NamedPrimitiveKinds.clear();
            generator.NamedArrayElementKinds.clear();
            generator.NamedArrayTypes.clear();
            generator.NamedRuntimeArrayElementKinds.clear();
            generator.NamedClasses.clear();
            objectScopes = std::move(generator.ObjectScopes);
            generator.ObjectScopes.clear();
        }
        generator.ObjectScopes.emplace_back();
    }

    // Leaving the scope releases its objects, unless the code ending it
    // already jumped away (and released them; see releaseObjectScopes). A
    // function body releases its own before it returns.
    ~VariableScopeGuard() {
        if (startEmpty) {
            generator.ObjectScopes = std::move(objectScopes);
        } else {
            if (generator.Builder.GetInsertBlock() && !generator.isCurrentBlockTerminated()) {
                generator.releaseObjectScope(generator.ObjectScopes.back());
            }
            generator.ObjectScopes.pop_back();
        }
        if (startEmpty) {
            generator.NarrowedVariables = std::move(narrowedVariables);
        } else {
            // What the scope showed about its own variables ends with them;
            // a variable that hid one of the same name hides what is known
            // about that one too.
            for (auto it = generator.NarrowedVariables.begin(); it != generator.NarrowedVariables.end();) {
                const auto outer = namedValues.find(*it);
                const auto inner = generator.NamedValues.find(*it);
                const bool declaredHere = outer == namedValues.end() || inner == generator.NamedValues.end()
                    || outer->second != inner->second;
                it = declaredHere ? generator.NarrowedVariables.erase(it) : std::next(it);
            }
        }
        generator.NamedValues = std::move(namedValues);
        generator.NamedPrimitiveKinds = std::move(namedPrimitiveKinds);
        generator.NamedArrayElementKinds = std::move(namedArrayElementKinds);
        generator.NamedArrayTypes = std::move(namedArrayTypes);
        generator.NamedRuntimeArrayElementKinds = std::move(namedRuntimeArrayElementKinds);
        generator.NamedClasses = std::move(namedClasses);
        generator.NamedNullableTypes = std::move(namedNullableTypes);
    }

    VariableScopeGuard(const VariableScopeGuard&) = delete;
    VariableScopeGuard& operator=(const VariableScopeGuard&) = delete;

private:
    CodeGenerator& generator;
    bool startEmpty;
    std::vector<std::vector<llvm::AllocaInst*>> objectScopes;
    std::map<std::string, llvm::AllocaInst*> namedValues;
    std::map<std::string, PrimitiveTypeAST::PrimitiveKind> namedPrimitiveKinds;
    std::map<std::string, PrimitiveTypeAST::PrimitiveKind> namedArrayElementKinds;
    std::map<std::string, llvm::ArrayType*> namedArrayTypes;
    std::map<std::string, PrimitiveTypeAST::PrimitiveKind> namedRuntimeArrayElementKinds;
    std::map<std::string, std::string> namedClasses;
    std::map<std::string, ValueType> namedNullableTypes;
    std::set<std::string> narrowedVariables;
};

// For a loop or switch: the variables it assigns aren't narrowed while it
// runs, since a later pass or case may follow the assignment, and once it is
// done they are only narrowed by `after` (what the condition that ended the
// loop showed).
class CodeGenerator::NarrowingScope {
public:
    NarrowingScope(CodeGenerator& generator, std::initializer_list<const StmtAST*> statements) : generator(generator) {
        for (const StmtAST* statement : statements) {
            if (statement) {
                for (const std::string& name : assignedVariables(*statement)) {
                    generator.NarrowedVariables.erase(name);
                }
            }
        }
        saved = generator.NarrowedVariables;
    }
    ~NarrowingScope() {
        saved.insert(after.begin(), after.end());
        generator.NarrowedVariables = std::move(saved);
    }
    NarrowingScope(const NarrowingScope&) = delete;
    NarrowingScope& operator=(const NarrowingScope&) = delete;

    std::set<std::string> after;

private:
    CodeGenerator& generator;
    std::set<std::string> saved;
};

CodeGenerator::CodeGenerator()
    : TheContext(), Builder(TheContext), TheModule(nullptr), NamedValues(), NamedPrimitiveKinds(), ValuePrimitiveKinds(), CurrentFunction(nullptr) {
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

// Declares a variable. It holds no object unless the declaration of a class
// type records one afterwards.
void CodeGenerator::setNamedValue(const std::string& name, llvm::AllocaInst* value) {
    NamedValues[name] = value;
    NamedClasses.erase(name);
    NamedNullableTypes.erase(name);
    NarrowedVariables.erase(name);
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
    if (dynamic_cast<const NullableTypeAST*>(typeAST)) {
        return getNullableLLVMType(valueTypeOf(typeAST));
    }
    if (dynamic_cast<const ClassTypeAST*>(typeAST)) {
        return llvm::PointerType::getUnqual(TheContext); // a reference to the object
    }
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
            return llvm::Type::getInt32Ty(TheContext);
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

llvm::FunctionCallee CodeGenerator::getPrintfFunction() {
    llvm::Type* int8PointerType = llvm::PointerType::getUnqual(TheContext);
    llvm::FunctionType* printfType = llvm::FunctionType::get(
        llvm::Type::getInt32Ty(TheContext),
        {int8PointerType},
        true
    );
    return TheModule->getOrInsertFunction("printf", printfType);
}

// A `str` points to a header followed by its UTF-8 bytes and a NUL:
// { i64 byteLength, i64 length (in characters), i8 isAscii, bytes }. The bytes
// start at offset 17 in every str, literal or built at runtime. A str is
// immutable, so values are shared freely; runtime strings are never freed
// until reference counting arrives (v0.3).
llvm::StructType* CodeGenerator::getStrHeaderType() {
    if (llvm::StructType* existing = llvm::StructType::getTypeByName(TheContext, "bp.str")) {
        return existing;
    }
    llvm::Type* int64Type = llvm::Type::getInt64Ty(TheContext);
    llvm::Type* int8Type = llvm::Type::getInt8Ty(TheContext);
    return llvm::StructType::create(TheContext, {int64Type, int64Type, int8Type, llvm::ArrayType::get(int8Type, 0)}, "bp.str");
}

llvm::Value* CodeGenerator::strByteLength(llvm::IRBuilder<>& builder, llvm::Value* str) {
    return builder.CreateLoad(builder.getInt64Ty(), builder.CreateStructGEP(getStrHeaderType(), str, 0), "str.bytelen");
}

llvm::Value* CodeGenerator::strLength(llvm::IRBuilder<>& builder, llvm::Value* str) {
    return builder.CreateLoad(builder.getInt64Ty(), builder.CreateStructGEP(getStrHeaderType(), str, 1), "str.len");
}

llvm::Value* CodeGenerator::strIsAscii(llvm::IRBuilder<>& builder, llvm::Value* str) {
    llvm::Value* flag = builder.CreateLoad(builder.getInt8Ty(), builder.CreateStructGEP(getStrHeaderType(), str, 2), "str.ascii");
    return builder.CreateICmpNE(flag, builder.getInt8(0), "str.is.ascii");
}

llvm::Value* CodeGenerator::strBytes(llvm::IRBuilder<>& builder, llvm::Value* str) {
    return builder.CreateStructGEP(getStrHeaderType(), str, 3, "str.bytes");
}

// A str literal: a constant with its header filled in at compile time.
llvm::Value* CodeGenerator::createStrLiteral(const std::string& text) {
    llvm::Type* int64Type = llvm::Type::getInt64Ty(TheContext);
    llvm::Type* int8Type = llvm::Type::getInt8Ty(TheContext);
    llvm::Constant* bytes = llvm::ConstantDataArray::getString(TheContext, text, true);
    llvm::StructType* type = llvm::StructType::get(TheContext, {int64Type, int64Type, int8Type, bytes->getType()});
    llvm::Constant* initializer = llvm::ConstantStruct::get(type, {
        llvm::ConstantInt::get(int64Type, text.size()),
        llvm::ConstantInt::get(int64Type, utf8::countCodePoints(text)),
        llvm::ConstantInt::get(int8Type, utf8::isAscii(text) ? 1 : 0),
        bytes,
    });
    auto* global = new llvm::GlobalVariable(*TheModule, type, true, llvm::GlobalValue::PrivateLinkage, initializer, "str.literal");
    global->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    global->setAlignment(llvm::Align(8));
    setValuePrimitiveKind(global, PrimitiveTypeAST::STR);
    return global;
}

// Creates the internal function `name` on first use, with `build` filling
// in its body through its own builder.
llvm::Function* CodeGenerator::getOrCreateRuntimeFunction(const std::string& name, llvm::FunctionType* type,
                                                          const std::function<void(llvm::Function*, llvm::IRBuilder<>&)>& build) {
    if (llvm::Function* existing = TheModule->getFunction(name)) {
        return existing;
    }
    llvm::Function* function = llvm::Function::Create(type, llvm::Function::InternalLinkage, name, *TheModule);
    llvm::IRBuilder<> builder(llvm::BasicBlock::Create(TheContext, "entry", function));
    build(function, builder);
    return function;
}

// The length of the UTF-8 sequence that starts with the byte `lead`.
llvm::Value* CodeGenerator::emitUtf8SequenceLength(llvm::IRBuilder<>& builder, llvm::Value* lead) {
    llvm::Value* length = builder.CreateSelect(builder.CreateICmpULT(lead, builder.getInt8(0xF0)), builder.getInt64(3), builder.getInt64(4));
    length = builder.CreateSelect(builder.CreateICmpULT(lead, builder.getInt8(0xE0)), builder.getInt64(2), length);
    return builder.CreateSelect(builder.CreateICmpULT(lead, builder.getInt8(0x80)), builder.getInt64(1), length, "utf8.len");
}

// i32 bp.utf8.decode(ptr p): the character whose UTF-8 encoding starts at p.
llvm::Function* CodeGenerator::getUtf8DecodeFunction() {
    llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
    auto* type = llvm::FunctionType::get(llvm::Type::getInt32Ty(TheContext), {pointerType}, false);
    return getOrCreateRuntimeFunction("bp.utf8.decode", type, [&](llvm::Function* function, llvm::IRBuilder<>& b) {
        llvm::Value* bytes = function->getArg(0);
        auto byteAt = [&](unsigned i) {
            llvm::Value* byte = b.CreateLoad(b.getInt8Ty(), b.CreateConstGEP1_64(b.getInt8Ty(), bytes, i));
            return b.CreateZExt(byte, b.getInt32Ty());
        };
        auto continuation = [&](unsigned i, unsigned shift) {
            return b.CreateShl(b.CreateAnd(byteAt(i), 0x3F), shift);
        };
        llvm::BasicBlock* one = llvm::BasicBlock::Create(TheContext, "one", function);
        llvm::BasicBlock* multi = llvm::BasicBlock::Create(TheContext, "multi", function);
        llvm::BasicBlock* two = llvm::BasicBlock::Create(TheContext, "two", function);
        llvm::BasicBlock* longer = llvm::BasicBlock::Create(TheContext, "longer", function);
        llvm::BasicBlock* three = llvm::BasicBlock::Create(TheContext, "three", function);
        llvm::BasicBlock* four = llvm::BasicBlock::Create(TheContext, "four", function);

        llvm::Value* lead = byteAt(0);
        b.CreateCondBr(b.CreateICmpULT(lead, b.getInt32(0x80)), one, multi);
        b.SetInsertPoint(one);
        b.CreateRet(lead);
        b.SetInsertPoint(multi);
        b.CreateCondBr(b.CreateICmpULT(lead, b.getInt32(0xE0)), two, longer);
        b.SetInsertPoint(two);
        b.CreateRet(b.CreateOr(b.CreateShl(b.CreateAnd(lead, 0x1F), 6), continuation(1, 0)));
        b.SetInsertPoint(longer);
        b.CreateCondBr(b.CreateICmpULT(lead, b.getInt32(0xF0)), three, four);
        b.SetInsertPoint(three);
        b.CreateRet(b.CreateOr(b.CreateOr(b.CreateShl(b.CreateAnd(lead, 0x0F), 12), continuation(1, 6)), continuation(2, 0)));
        b.SetInsertPoint(four);
        b.CreateRet(b.CreateOr(b.CreateOr(b.CreateShl(b.CreateAnd(lead, 0x07), 18), continuation(1, 12)),
                               b.CreateOr(continuation(2, 6), continuation(3, 0))));
    });
}

// i64 bp.utf8.encode(i32 c, ptr out): writes the UTF-8 encoding of c (1 to 4
// bytes) to out and returns its length.
llvm::Function* CodeGenerator::getUtf8EncodeFunction() {
    llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
    auto* type = llvm::FunctionType::get(llvm::Type::getInt64Ty(TheContext), {llvm::Type::getInt32Ty(TheContext), pointerType}, false);
    return getOrCreateRuntimeFunction("bp.utf8.encode", type, [&](llvm::Function* function, llvm::IRBuilder<>& b) {
        llvm::Value* c = function->getArg(0);
        llvm::Value* out = function->getArg(1);
        auto store = [&](unsigned i, llvm::Value* value) {
            b.CreateStore(b.CreateTrunc(value, b.getInt8Ty()), b.CreateConstGEP1_64(b.getInt8Ty(), out, i));
        };
        auto continuation = [&](unsigned shift) {
            return b.CreateOr(b.CreateAnd(b.CreateLShr(c, shift), 0x3F), 0x80);
        };
        llvm::BasicBlock* one = llvm::BasicBlock::Create(TheContext, "one", function);
        llvm::BasicBlock* multi = llvm::BasicBlock::Create(TheContext, "multi", function);
        llvm::BasicBlock* two = llvm::BasicBlock::Create(TheContext, "two", function);
        llvm::BasicBlock* longer = llvm::BasicBlock::Create(TheContext, "longer", function);
        llvm::BasicBlock* three = llvm::BasicBlock::Create(TheContext, "three", function);
        llvm::BasicBlock* four = llvm::BasicBlock::Create(TheContext, "four", function);

        b.CreateCondBr(b.CreateICmpULT(c, b.getInt32(0x80)), one, multi);
        b.SetInsertPoint(one);
        store(0, c);
        b.CreateRet(b.getInt64(1));
        b.SetInsertPoint(multi);
        b.CreateCondBr(b.CreateICmpULT(c, b.getInt32(0x800)), two, longer);
        b.SetInsertPoint(two);
        store(0, b.CreateOr(b.CreateLShr(c, 6), 0xC0));
        store(1, continuation(0));
        b.CreateRet(b.getInt64(2));
        b.SetInsertPoint(longer);
        b.CreateCondBr(b.CreateICmpULT(c, b.getInt32(0x10000)), three, four);
        b.SetInsertPoint(three);
        store(0, b.CreateOr(b.CreateLShr(c, 12), 0xE0));
        store(1, continuation(6));
        store(2, continuation(0));
        b.CreateRet(b.getInt64(3));
        b.SetInsertPoint(four);
        store(0, b.CreateOr(b.CreateLShr(c, 18), 0xF0));
        store(1, continuation(12));
        store(2, continuation(6));
        store(3, continuation(0));
        b.CreateRet(b.getInt64(4));
    });
}

llvm::FunctionCallee CodeGenerator::getMallocFunction() {
    llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
    return TheModule->getOrInsertFunction("malloc", llvm::FunctionType::get(pointerType, {llvm::Type::getInt64Ty(TheContext)}, false));
}

// ptr bp.str.make(ptr bytes, i64 n): a new str holding a copy of n bytes of
// valid UTF-8, with its length and ASCII flag counted.
llvm::Function* CodeGenerator::getStrMakeFunction() {
    llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
    auto* type = llvm::FunctionType::get(pointerType, {pointerType, llvm::Type::getInt64Ty(TheContext)}, false);
    return getOrCreateRuntimeFunction("bp.str.make", type, [&](llvm::Function* function, llvm::IRBuilder<>& b) {
        llvm::Value* bytes = function->getArg(0);
        llvm::Value* n = function->getArg(1);
        llvm::Value* result = b.CreateCall(getMallocFunction(), {b.CreateAdd(n, b.getInt64(18))}, "str");
        b.CreateStore(n, b.CreateStructGEP(getStrHeaderType(), result, 0));
        llvm::Value* target = strBytes(b, result);
        b.CreateMemCpy(target, llvm::MaybeAlign(1), bytes, llvm::MaybeAlign(1), n);
        b.CreateStore(b.getInt8(0), b.CreateGEP(b.getInt8Ty(), target, n));

        // Count the characters (the bytes that aren't 10xxxxxx) and look for non-ASCII bytes.
        llvm::BasicBlock* entry = b.GetInsertBlock();
        llvm::BasicBlock* loop = llvm::BasicBlock::Create(TheContext, "loop", function);
        llvm::BasicBlock* done = llvm::BasicBlock::Create(TheContext, "done", function);
        b.CreateCondBr(b.CreateICmpEQ(n, b.getInt64(0)), done, loop);
        b.SetInsertPoint(loop);
        llvm::PHINode* index = b.CreatePHI(b.getInt64Ty(), 2, "i");
        llvm::PHINode* count = b.CreatePHI(b.getInt64Ty(), 2, "count");
        llvm::PHINode* ascii = b.CreatePHI(b.getInt1Ty(), 2, "ascii");
        llvm::Value* byte = b.CreateLoad(b.getInt8Ty(), b.CreateGEP(b.getInt8Ty(), bytes, index));
        llvm::Value* startsCharacter = b.CreateICmpNE(b.CreateAnd(byte, 0xC0), b.getInt8(0x80));
        llvm::Value* nextCount = b.CreateAdd(count, b.CreateZExt(startsCharacter, b.getInt64Ty()));
        llvm::Value* nextAscii = b.CreateAnd(ascii, b.CreateICmpULT(byte, b.getInt8(0x80)));
        llvm::Value* nextIndex = b.CreateAdd(index, b.getInt64(1));
        index->addIncoming(b.getInt64(0), entry);
        index->addIncoming(nextIndex, loop);
        count->addIncoming(b.getInt64(0), entry);
        count->addIncoming(nextCount, loop);
        ascii->addIncoming(b.getTrue(), entry);
        ascii->addIncoming(nextAscii, loop);
        b.CreateCondBr(b.CreateICmpEQ(nextIndex, n), done, loop);

        b.SetInsertPoint(done);
        llvm::PHINode* finalCount = b.CreatePHI(b.getInt64Ty(), 2, "length");
        finalCount->addIncoming(b.getInt64(0), entry);
        finalCount->addIncoming(nextCount, loop);
        llvm::PHINode* finalAscii = b.CreatePHI(b.getInt1Ty(), 2, "is.ascii");
        finalAscii->addIncoming(b.getTrue(), entry);
        finalAscii->addIncoming(nextAscii, loop);
        b.CreateStore(finalCount, b.CreateStructGEP(getStrHeaderType(), result, 1));
        b.CreateStore(b.CreateZExt(finalAscii, b.getInt8Ty()), b.CreateStructGEP(getStrHeaderType(), result, 2));
        b.CreateRet(result);
    });
}

// ptr bp.str.concat(ptr a, ptr b): a new str holding a followed by b.
llvm::Function* CodeGenerator::getStrConcatFunction() {
    llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
    auto* type = llvm::FunctionType::get(pointerType, {pointerType, pointerType}, false);
    return getOrCreateRuntimeFunction("bp.str.concat", type, [&](llvm::Function* function, llvm::IRBuilder<>& b) {
        llvm::Value* left = function->getArg(0);
        llvm::Value* right = function->getArg(1);
        llvm::Value* leftBytes = strByteLength(b, left);
        llvm::Value* rightBytes = strByteLength(b, right);
        llvm::Value* n = b.CreateAdd(leftBytes, rightBytes);
        llvm::Value* result = b.CreateCall(getMallocFunction(), {b.CreateAdd(n, b.getInt64(18))}, "str");
        b.CreateStore(n, b.CreateStructGEP(getStrHeaderType(), result, 0));
        b.CreateStore(b.CreateAdd(strLength(b, left), strLength(b, right)), b.CreateStructGEP(getStrHeaderType(), result, 1));
        llvm::Value* ascii = b.CreateAnd(strIsAscii(b, left), strIsAscii(b, right));
        b.CreateStore(b.CreateZExt(ascii, b.getInt8Ty()), b.CreateStructGEP(getStrHeaderType(), result, 2));
        llvm::Value* target = strBytes(b, result);
        b.CreateMemCpy(target, llvm::MaybeAlign(1), strBytes(b, left), llvm::MaybeAlign(1), leftBytes);
        b.CreateMemCpy(b.CreateGEP(b.getInt8Ty(), target, leftBytes), llvm::MaybeAlign(1), strBytes(b, right), llvm::MaybeAlign(1), rightBytes);
        b.CreateStore(b.getInt8(0), b.CreateGEP(b.getInt8Ty(), target, n));
        b.CreateRet(result);
    });
}

// i32 bp.str.charAt(ptr s, i64 i): the character at index i, counted in
// characters. O(1) for ASCII strings; other strings are scanned from the
// start. An index past the end aborts.
llvm::Function* CodeGenerator::getStrCharAtFunction() {
    llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
    auto* type = llvm::FunctionType::get(llvm::Type::getInt32Ty(TheContext), {pointerType, llvm::Type::getInt64Ty(TheContext)}, false);
    return getOrCreateRuntimeFunction("bp.str.charAt", type, [&](llvm::Function* function, llvm::IRBuilder<>& b) {
        llvm::Value* str = function->getArg(0);
        llvm::Value* index = function->getArg(1);
        llvm::BasicBlock* outOfBounds = llvm::BasicBlock::Create(TheContext, "out.of.bounds", function);
        llvm::BasicBlock* inBounds = llvm::BasicBlock::Create(TheContext, "in.bounds", function);
        llvm::BasicBlock* ascii = llvm::BasicBlock::Create(TheContext, "ascii", function);
        llvm::BasicBlock* scanStart = llvm::BasicBlock::Create(TheContext, "scan.start", function);
        llvm::BasicBlock* scan = llvm::BasicBlock::Create(TheContext, "scan", function);
        llvm::BasicBlock* found = llvm::BasicBlock::Create(TheContext, "found", function);

        b.CreateCondBr(b.CreateICmpUGE(index, strLength(b, str)), outOfBounds, inBounds);
        b.SetInsertPoint(outOfBounds);
        b.CreateCall(getOrCreatePanicFunction(), {b.CreateGlobalString("String index out of bounds", "check.message")});
        b.CreateUnreachable();

        b.SetInsertPoint(inBounds);
        llvm::Value* bytes = strBytes(b, str);
        b.CreateCondBr(strIsAscii(b, str), ascii, scanStart);
        b.SetInsertPoint(ascii);
        b.CreateRet(b.CreateZExt(b.CreateLoad(b.getInt8Ty(), b.CreateGEP(b.getInt8Ty(), bytes, index)), b.getInt32Ty()));

        b.SetInsertPoint(scanStart);
        b.CreateBr(scan);
        b.SetInsertPoint(scan);
        llvm::PHINode* offset = b.CreatePHI(b.getInt64Ty(), 2, "offset");
        llvm::PHINode* count = b.CreatePHI(b.getInt64Ty(), 2, "count");
        llvm::Value* position = b.CreateGEP(b.getInt8Ty(), bytes, offset);
        llvm::Value* nextOffset = b.CreateAdd(offset, emitUtf8SequenceLength(b, b.CreateLoad(b.getInt8Ty(), position)));
        llvm::Value* nextCount = b.CreateAdd(count, b.getInt64(1));
        offset->addIncoming(b.getInt64(0), scanStart);
        offset->addIncoming(nextOffset, scan);
        count->addIncoming(b.getInt64(0), scanStart);
        count->addIncoming(nextCount, scan);
        b.CreateCondBr(b.CreateICmpEQ(count, index), found, scan);
        b.SetInsertPoint(found);
        b.CreateRet(b.CreateCall(getUtf8DecodeFunction(), {position}));
    });
}

// Writes the UTF-8 encoding of a char to a buffer in the current function
// and returns the buffer and the number of bytes.
std::pair<llvm::Value*, llvm::Value*> CodeGenerator::encodeChar(llvm::Value* character) {
    llvm::AllocaInst* buffer = createEntryBlockAlloca(CurrentFunction, llvm::ArrayType::get(llvm::Type::getInt8Ty(TheContext), 5), "char.utf8");
    llvm::Value* length = Builder.CreateCall(getUtf8EncodeFunction(), {character, buffer}, "char.utf8.len");
    return {buffer, length};
}

// `value` as a str, written the way DefaultLogger.log shows it.
llvm::Value* CodeGenerator::convertToStr(llvm::Value* value) {
    const PrimitiveTypeAST::PrimitiveKind kind = inferPrimitiveKind(value);
    if (kind == PrimitiveTypeAST::STR) {
        return value;
    }
    if (!CurrentFunction) {
        return logError("str conversion outside of function");
    }

    llvm::Value* result = nullptr;
    if (kind == PrimitiveTypeAST::BOOL) {
        result = Builder.CreateSelect(value, createStrLiteral("true"), createStrLiteral("false"), "boolstr");
    } else if (kind == PrimitiveTypeAST::CHAR) {
        auto [buffer, length] = encodeChar(value);
        result = Builder.CreateCall(getStrMakeFunction(), {buffer, length}, "charstr");
    } else {
        std::string format;
        std::vector<llvm::Value*> arguments;
        if (value->getType()->isArrayTy() || !getPrintfArguments(value, format, arguments)) {
            return logError("Only primitive values can be added to a str");
        }
        // Enough for every value: the longest is an f64 near its maximum in
        // %f notation, 309 digits and 7 more characters.
        const unsigned bufferSize = 512;
        llvm::AllocaInst* buffer = createEntryBlockAlloca(CurrentFunction, llvm::ArrayType::get(llvm::Type::getInt8Ty(TheContext), bufferSize), "str.format");
        llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
        llvm::FunctionCallee snprintfFunction = TheModule->getOrInsertFunction("snprintf",
            llvm::FunctionType::get(llvm::Type::getInt32Ty(TheContext), {pointerType, llvm::Type::getInt64Ty(TheContext), pointerType}, true));
        arguments.insert(arguments.begin(), {buffer, Builder.getInt64(bufferSize), Builder.CreateGlobalString(format)});
        llvm::Value* length = Builder.CreateZExt(Builder.CreateCall(snprintfFunction, arguments, "str.written"), Builder.getInt64Ty());
        result = Builder.CreateCall(getStrMakeFunction(), {buffer, length}, "formatstr");
    }
    setValuePrimitiveKind(result, PrimitiveTypeAST::STR);
    return result;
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
    llvm::Value* value = llvm::ConstantInt::get(llvm::Type::getInt32Ty(TheContext), node.getValue());
    setValuePrimitiveKind(value, PrimitiveTypeAST::CHAR);
    return value;
}

llvm::Value* CodeGenerator::visit(StrExprAST& node) {
    return createStrLiteral(node.getValue());
}

llvm::Value* CodeGenerator::visit(IdentifierExprAST& node) {
    return loadVariable(node.getName());
}

// The field `name` of the current class, or null if it has none (or code
// outside a class is being generated).
const CodeGenerator::ClassInfo::Field* CodeGenerator::findField(const std::string& name) const {
    if (!CurrentClass) {
        return nullptr;
    }
    return lookupField(*CurrentClass, name);
}

// The field `name` of class `owner`, declared there or inherited, or null if
// it has none. Reports nothing: see findInstanceField and findStaticField.
const CodeGenerator::ClassInfo::Field* CodeGenerator::lookupField(const ClassInfo& owner, const std::string& name) const {
    for (const ClassInfo* info = &owner; info; info = info->superclass) {
        auto field = info->fields.find(name);
        if (field != info->fields.end()) {
            return &field->second;
        }
    }
    return nullptr;
}

// The overloads of the method `name` of class `owner`, declared there or
// inherited, without the inherited ones it overrides. Empty if it has none.
std::vector<const CodeGenerator::ClassInfo::Method*> CodeGenerator::lookupMethods(const ClassInfo& owner,
                                                                                  const std::string& name) const {
    std::vector<const ClassInfo::Method*> overloads;
    for (const ClassInfo* info = &owner; info; info = info->superclass) {
        auto declared = info->methods.find(name);
        if (declared == info->methods.end()) {
            continue;
        }
        for (const ClassInfo::Method& method : declared->second) {
            const bool overridden = std::any_of(overloads.begin(), overloads.end(), [&](const ClassInfo::Method* other) {
                return sameParameterTypes(other->params(), method.params());
            });
            if (!overridden) {
                overloads.push_back(&method);
            }
        }
    }
    return overloads;
}

// Whether two parameter lists have the same types, in the same order.
bool CodeGenerator::sameParameterTypes(const std::vector<std::unique_ptr<TypedIdentifierAST>>& a,
                                       const std::vector<std::unique_ptr<TypedIdentifierAST>>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (!sameType(a[i]->getType(), b[i]->getType())) {
            return false;
        }
    }
    return true;
}

// The name of a type, as written in a program.
std::string CodeGenerator::typeName(const TypeAST* type) {
    return spellType(*type);
}

// `name` with the parameter types of `method`, as "C.f(i32, str)": tells
// overloads apart in error messages.
std::string CodeGenerator::describeSignature(const std::string& name, const ClassInfo::Method& method) {
    std::string signature = name + "(";
    for (size_t i = 0; i < method.params().size(); ++i) {
        signature += (i ? ", " : "") + typeName(method.params()[i]->getType());
    }
    return signature + ")";
}

// The parameters of a method or constructor; none for an implicit constructor.
const std::vector<std::unique_ptr<TypedIdentifierAST>>& CodeGenerator::ClassInfo::Method::params() const {
    static const std::vector<std::unique_ptr<TypedIdentifierAST>> none;
    return ast ? ast->getParams() : none;
}

// Whether `subclass` is `superclass` or inherits from it.
bool CodeGenerator::isSubclassOf(const ClassInfo* subclass, const ClassInfo& superclass) {
    for (; subclass; subclass = subclass->superclass) {
        if (subclass == &superclass) {
            return true;
        }
    }
    return false;
}

// The code being generated, when it has no object: for error messages.
std::string CodeGenerator::codeWithoutObject() const {
    return InSuperArguments ? "the arguments of super(...)" : "a static method or static field initializer";
}

// The static field `ClassName.name`; reports an error and returns null if
// there is no such class or static field.
const CodeGenerator::ClassInfo::Field* CodeGenerator::findStaticField(const std::string& className, const std::string& name) {
    auto owner = Classes.find(className);
    if (owner == Classes.end()) {
        logError(("Unknown class '" + className + "'").c_str());
        return nullptr;
    }
    const ClassInfo::Field* field = lookupField(owner->second, name);
    if (!field) {
        logError(("Class '" + className + "' has no field '" + name + "'").c_str());
        return nullptr;
    }
    if (!field->isStatic()) {
        logError(("Field '" + field->owner->name + "." + name + "' is not static, so it needs an object").c_str());
        return nullptr;
    }
    if (!checkAccess(*field->owner, field->access, "Field '" + field->owner->name + "." + name + "'")) {
        return nullptr;
    }
    return field;
}

// Where a field of the current object, or a static field, is stored. An
// instance field needs an object: in a static method there is none.
llvm::Value* CodeGenerator::fieldPointer(const std::string& name, const ClassInfo::Field& field) {
    if (field.isStatic()) {
        return field.global;
    }
    if (!CurrentThis) {
        return logError(("Field '" + name + "' is not static, so " + codeWithoutObject() + " can't use it").c_str());
    }
    return instanceFieldPointer(CurrentThis, name, field);
}

// Where the instance field `field` of `object` is stored. The fields of the
// class that declares it start every subclass's object the same way.
llvm::Value* CodeGenerator::instanceFieldPointer(llvm::Value* object, const std::string& name, const ClassInfo::Field& field) {
    return Builder.CreateStructGEP(field.owner->type, object, field.index, name + ".ptr");
}

// The instance field `name` of class `owner`; reports an error and returns
// null if it has no such field, or only a static one.
const CodeGenerator::ClassInfo::Field* CodeGenerator::findInstanceField(const ClassInfo& owner, const std::string& name) {
    const ClassInfo::Field* field = lookupField(owner, name);
    if (!field) {
        logError(("Class '" + owner.name + "' has no field '" + name + "'").c_str());
        return nullptr;
    }
    const std::string fullName = field->owner->name + "." + name;
    if (field->isStatic()) {
        logError(("Field '" + fullName + "' is static, so it is used through its class: " + fullName).c_str());
        return nullptr;
    }
    if (!checkAccess(*field->owner, field->access, "Field '" + fullName + "'")) {
        return nullptr;
    }
    return field;
}

// The class of the object a local variable or parameter holds, or null if it
// holds none.
const CodeGenerator::ClassInfo* CodeGenerator::findObjectVariable(const std::string& name) const {
    auto it = NamedClasses.find(name);
    return it == NamedClasses.end() ? nullptr : &Classes.at(it->second);
}

// Whether the code being generated can use a member of class `owner` with
// `access`; reports an error if not. `owner` is the class that declares the
// member, and `member` describes it, as "Field 'C.x'".
bool CodeGenerator::checkAccess(const ClassInfo& owner, Access access, const std::string& member) {
    if (access == Access::Public || CurrentClass == &owner
        || (access == Access::Protected && isSubclassOf(CurrentClass, owner))) {
        return true;
    }
    logError((member + " is " + (access == Access::Private ? "private, so only class '" + owner.name + "' can use it"
                                                           : "protected, so only class '" + owner.name + "' and its subclasses can use it")).c_str());
    return false;
}

// The value of the field `name` of class `owner`: a static field, or a field
// of `object` (null in static code). An object is only produced with
// `objectAllowed`: see codegenObjectValue. An object field holds null until
// it is assigned, which a method called by a field initializer or by the
// constructor could see: reading it then aborts.
//
// A field initializer can only read the fields declared before its own
// field, however it names them: `b`, `this.b` or `ClassName.b`.
llvm::Value* CodeGenerator::loadField(const ClassInfo& owner, llvm::Value* object, const std::string& name,
                                      const ClassInfo::Field& field, bool objectAllowed, bool nullableAllowed) {
    const std::string fullName = field.owner->name + "." + name;
    const bool ofObjectBeingInitialized = field.isStatic() || object == CurrentThis;
    if (field.owner == CurrentClass && ofObjectBeingInitialized && field.isStatic() == VisibleFieldsAreStatic
        && field.index >= VisibleFieldCount) {
        return logError(("Field '" + name + "' is read in a field initializer before it is initialized").c_str());
    }
    if (field.nullable && !nullableAllowed) {
        return logError(mayBeNull("Field '" + fullName + "'").c_str());
    }
    if (field.objectClass && !objectAllowed) {
        return reportObjectValue("Field '" + fullName + "'", *field.objectClass);
    }
    llvm::Value* pointer = field.global;
    if (!field.isStatic()) {
        if (!object) {
            return logError(("Field '" + name + "' is not static, so " + codeWithoutObject() + " can't use it").c_str());
        }
        pointer = instanceFieldPointer(object, name, field);
    }
    if (field.nullable) {
        return Builder.CreateLoad(getNullableLLVMType(fieldValueType(field)), pointer, name + ".val");
    }
    if (field.objectClass) {
        llvm::Value* reference = Builder.CreateLoad(Builder.getPtrTy(), pointer, name + ".val");
        emitRuntimeCheck(Builder.CreateIsNull(reference), "Field '" + fullName + "' was read before it was assigned");
        return reference;
    }
    llvm::Value* loadedValue = Builder.CreateLoad(getLLVMType(field.kind), pointer, name + ".val");
    setValuePrimitiveKind(loadedValue, field.kind);
    return loadedValue;
}

// Reports that an object is used where only primitive values can go.
llvm::Value* CodeGenerator::reportObjectValue(const std::string& what, const ClassInfo& objectClass) {
    return logError((what + " is an object of class '" + objectClass.name + "', which can't be used here: so far objects "
                     "can only be stored, passed, returned, compared with == and !=, and used through their fields and "
                     "methods").c_str());
}

// The value of a local variable or parameter, or else of a field of the
// current object: locals hide fields of the same name. An object is only
// produced with `objectAllowed`: see codegenObjectValue.
llvm::Value* CodeGenerator::loadVariable(const std::string& name, bool objectAllowed) {
    if (const ClassInfo* objectClass = findObjectVariable(name); objectClass && !objectAllowed) {
        return reportObjectValue("Variable '" + name + "'", *objectClass);
    }
    if (llvm::AllocaInst* alloca = getNamedValue(name)) {
        if (std::optional<ValueType> nullable = nullableVariableType(name)) {
            if (!NarrowedVariables.count(name)) {
                return logError(mayBeNull("Variable '" + name + "'").c_str());
            }
            return unwrapNullable(Builder.CreateLoad(alloca->getAllocatedType(), alloca, name + ".val"), *nullable);
        }
        llvm::Value* loadedValue = Builder.CreateLoad(alloca->getAllocatedType(), alloca, name + ".val");
        PrimitiveTypeAST::PrimitiveKind primitiveKind;
        if (getNamedPrimitiveKind(name, primitiveKind)) {
            setValuePrimitiveKind(loadedValue, primitiveKind);
        }
        return loadedValue;
    }

    if (const ClassInfo::Field* field = findField(name)) {
        if (!checkAccess(*field->owner, field->access, "Field '" + field->owner->name + "." + name + "'")) {
            return nullptr;
        }
        return loadField(*CurrentClass, CurrentThis, name, *field, objectAllowed);
    }

    return logError(("Unknown variable '" + name + "'").c_str());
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
    if (type->isPointerTy()) {
        return PrimitiveTypeAST::STR;
    }
    return PrimitiveTypeAST::VOID; // an array: not a primitive value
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
    if (from == PrimitiveTypeAST::CHAR) {
        return to == PrimitiveTypeAST::UINT32 || to == PrimitiveTypeAST::INT64 || to == PrimitiveTypeAST::UINT64;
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
bool CodeGenerator::checkCastInRange(llvm::Value* failed, const std::string& description, const std::string& problem) {
    if (auto* constant = llvm::dyn_cast<llvm::ConstantInt>(failed)) {
        if (constant->isOne()) {
            logError(("Constant " + problem + " in cast from " + description).c_str());
            return false;
        }
        return true;
    }
    emitRuntimeCheck(failed, "Value " + problem + " in cast from " + description);
    return true;
}

// Integer (or `char`, an unsigned code point) to integer or `char`. A value
// the target can't represent aborts: it must convert back to itself, with
// the same sign, and be a Unicode scalar value for `char`.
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
        if (targetKind == PrimitiveTypeAST::CHAR) {
            // A char is a Unicode scalar value: at most U+10FFFF, no surrogates.
            llvm::Value* tooLarge = Builder.CreateICmpUGT(result, Builder.getInt32(0x10FFFF), "cast.char.large");
            llvm::Value* surrogate = Builder.CreateICmpULT(Builder.CreateSub(result, Builder.getInt32(0xD800)), Builder.getInt32(0x800), "cast.char.surrogate");
            failed = Builder.CreateOr(failed, Builder.CreateOr(tooLarge, surrogate), "cast.char");
        }
        if (!checkCastInRange(failed, description, targetKind == PrimitiveTypeAST::CHAR ? "is not a Unicode scalar value" : "out of range")) {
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
    if (const auto* classType = dynamic_cast<const ClassTypeAST*>(node.getType())) {
        const ClassInfo* target = castTargetClass(classType->getName());
        return target ? reportObjectValue("The cast '(" + target->name + ")'", *target) : nullptr;
    }
    const PrimitiveTypeAST* targetType = getPrimitiveType(node.getType());
    if (!targetType) {
        return logError("Invalid cast target type");
    }
    if (std::optional<ValueType> nullable = nullableTypeOfExpr(*node.getOperand())) {
        if (nullable->objectClass) {
            return logError(("Cannot cast an object of class '" + nullable->objectClass->name + "' to "
                             + getPrimitiveTypeName(targetType->getKind())).c_str());
        }
        return codegenNullablePrimitiveCast(node, *nullable, targetType->getKind());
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
PrimitiveTypeAST::PrimitiveKind CodeGenerator::defaultConstantKind(const ConstantValue& constant) {
    if (constant.hasDecimalLiteral) {
        return PrimitiveTypeAST::FLOAT64;
    }
    if (!constant.value.isInteger()) {
        return PrimitiveTypeAST::FRACTIONAL64;
    }
    for (PrimitiveTypeAST::PrimitiveKind kind : {PrimitiveTypeAST::INT32, PrimitiveTypeAST::INT64}) {
        if (constantFitsKind(constant, kind, false, nullptr)) {
            return kind;
        }
    }
    return PrimitiveTypeAST::UINT64;
}

llvm::Value* CodeGenerator::materializeConstantWithDefaultType(const ConstantValue& constant) {
    return materializeConstant(constant, defaultConstantKind(constant), false);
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
    // Arrays have no primitive type (inferPrimitiveKind gives them VOID).
    auto name = [](PrimitiveTypeAST::PrimitiveKind kind) {
        return kind == PrimitiveTypeAST::VOID ? std::string("an array") : getPrimitiveTypeName(kind);
    };
    std::string message = "No operation '" + symbol + "' for " + name(left);
    if (left != right) {
        message += " and " + name(right);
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

    // The right operand only runs when the left one is true (`&&`) or false
    // (`||`), with what that shows about null.
    Builder.SetInsertPoint(rightBlock);
    std::set<std::string> leftTrue, leftFalse;
    conditionNarrowing(*node.getLHS(), leftTrue, leftFalse);
    const std::set<std::string> narrowed = NarrowedVariables;
    NarrowedVariables.insert(isAnd ? leftTrue.begin() : leftFalse.begin(), isAnd ? leftTrue.end() : leftFalse.end());
    llvm::Value* rightValue = node.getRHS()->codegen(*this);
    NarrowedVariables = narrowed;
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
    if (op == BinaryExprAST::EQUAL || op == BinaryExprAST::NOT_EQUAL) {
        if (involvesNull(node)) {
            return codegenNullableEquality(node);
        }
        const ClassInfo* leftClass = objectClassOf(*node.getLHS());
        const ClassInfo* rightClass = objectClassOf(*node.getRHS());
        if (leftClass || rightClass) {
            return codegenObjectEquality(node, leftClass, rightClass);
        }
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

    // str + any primitive value, in either order (str : Sum<Printable>).
    if (op == BinaryExprAST::PLUS
        && (inferPrimitiveKind(leftValue) == PrimitiveTypeAST::STR || inferPrimitiveKind(rightValue) == PrimitiveTypeAST::STR)) {
        leftValue = convertToStr(leftValue);
        rightValue = leftValue ? convertToStr(rightValue) : nullptr;
        if (!leftValue || !rightValue) {
            return nullptr;
        }
        llvm::Value* result = Builder.CreateCall(getStrConcatFunction(), {leftValue, rightValue}, "concat");
        setValuePrimitiveKind(result, PrimitiveTypeAST::STR);
        return result;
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

// `T[] name = {...};`, `T[] name = new T[n];` or `T[] name = new T[n](value);`:
// a fixed-size array on the stack, so `n` is a constant expression.
llvm::Value* CodeGenerator::codegenArrayDeclaration(VarDeclStmtAST& node, const ArrayTypeAST& arrayType) {
    llvm::Type* elemLLVMType = getLLVMType(arrayType.getElementType());
    if (!elemLLVMType) return logError("Invalid array element type");

    uint64_t arraySize = 0;
    std::vector<llvm::Value*> initValues;
    llvm::Value* fillValue = nullptr;

    if (const auto* literal = dynamic_cast<const ArrayLiteralExprAST*>(node.getInitializer())) {
        arraySize = literal->getElements().size();
        const PrimitiveTypeAST* elementType = getPrimitiveType(arrayType.getElementType());
        if (!elementType) return logError("Invalid array element type");
        for (const auto& elem : literal->getElements()) {
            llvm::Value* val = codegenWithExpectedType(*elem, elementType->getKind());
            if (!val) return nullptr;
            val = convertImplicitly(val, elementType->getKind());
            if (!val) return nullptr;
            initValues.push_back(val);
        }
    } else if (const auto* newExpr = dynamic_cast<const ArrayNewExprAST*>(node.getInitializer())) {
        const PrimitiveTypeAST* elementType = getPrimitiveType(arrayType.getElementType());
        const PrimitiveTypeAST* newType = getPrimitiveType(newExpr->getElementType());
        if (!elementType || !newType) return logError("Invalid array element type");
        if (elementType->getKind() != newType->getKind()) {
            return logError(("new " + getPrimitiveTypeName(newType->getKind()) + "[...] can't initialize a variable of type "
                             + getPrimitiveTypeName(elementType->getKind()) + "[]").c_str());
        }

        const ConstantResult size = evaluateConstantExpression(*newExpr->getSize());
        if (size.state == ConstantResult::Error) return logError(size.error.c_str());
        if (size.state != ConstantResult::Value) {
            return logError("Array size must be a constant expression: arrays are fixed-size and live on the stack");
        }
        std::string whyNot;
        if (!constantFitsKind(size.value, PrimitiveTypeAST::UINT32, false, &whyNot)) {
            return logError(("Invalid array size: " + whyNot).c_str());
        }
        arraySize = size.value.value.numerator.getZExtValue();

        if (newExpr->getFill()) {
            // Evaluated once, before the array exists, then stored in every element.
            fillValue = codegenWithExpectedType(*newExpr->getFill(), elementType->getKind());
            if (!fillValue) return nullptr;
            fillValue = convertImplicitly(fillValue, elementType->getKind());
            if (!fillValue) return nullptr;
        } else if (isFractionalPrimitiveKind(elementType->getKind())) {
            // A fraction's zero value is 0/1, not the all-zero bits.
            fillValue = materializeConstant(ConstantValue(), elementType->getKind(), false);
        } else if (elementType->getKind() == PrimitiveTypeAST::STR) {
            return logError("A str has no zero value, so new str[n] needs a fill value: write new str[n](\"\")");
        }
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
    } else if (fillValue && arraySize > 0) {
        llvm::Type* indexType = Builder.getInt64Ty();
        llvm::Value* zero64 = Builder.getInt64(0);
        llvm::BasicBlock* entryBlock = Builder.GetInsertBlock();
        llvm::BasicBlock* fillBlock = llvm::BasicBlock::Create(TheContext, "arr.fill", CurrentFunction);
        llvm::BasicBlock* doneBlock = llvm::BasicBlock::Create(TheContext, "arr.fill.end", CurrentFunction);
        Builder.CreateBr(fillBlock);
        Builder.SetInsertPoint(fillBlock);
        llvm::PHINode* index = Builder.CreatePHI(indexType, 2, "arr.fill.i");
        index->addIncoming(zero64, entryBlock);
        Builder.CreateStore(fillValue, Builder.CreateGEP(arrType, arrAlloca, {zero64, index}, "arr.fill.ptr"));
        llvm::Value* next = Builder.CreateAdd(index, Builder.getInt64(1), "arr.fill.next");
        index->addIncoming(next, fillBlock);
        Builder.CreateCondBr(Builder.CreateICmpEQ(next, Builder.getInt64(arraySize)), doneBlock, fillBlock);
        Builder.SetInsertPoint(doneBlock);
    } else if (!fillValue) {
        Builder.CreateStore(llvm::ConstantAggregateZero::get(arrType), arrAlloca);
    }

    setNamedValue(node.getName(), arrAlloca);
    NamedArrayTypes[node.getName()] = arrType;
    if (const auto* primitiveElementType = getPrimitiveType(arrayType.getElementType())) {
        NamedArrayElementKinds[node.getName()] = primitiveElementType->getKind();
    }
    return arrAlloca;
}

llvm::Value* CodeGenerator::visit(VarDeclStmtAST& node) {
    if (!CurrentFunction) {
        return logError("Variable declaration outside of function");
    }

    if (const auto* arrTypeAST = dynamic_cast<const ArrayTypeAST*>(node.getType())) {
        return codegenArrayDeclaration(node, *arrTypeAST);
    }

    if (dynamic_cast<const NullableTypeAST*>(node.getType())) {
        if (!checkTypeExists(node.getType(), "the declaration of '" + node.getName() + "'")) {
            return nullptr;
        }
        const ValueType type = valueTypeOf(node.getType());
        llvm::Value* value = node.getInitializer() ? codegenNullableValue(*node.getInitializer(), type) : nullValue(type);
        if (!value) {
            return nullptr;
        }
        if (type.objectClass) {
            llvm::AllocaInst* variable = createObjectVariable(node.getName());
            storeObject(variable, value);
            setNamedValue(node.getName(), variable);
            NamedClasses[node.getName()] = type.objectClass->name;
        } else {
            llvm::AllocaInst* variable = createEntryBlockAlloca(CurrentFunction, getNullableLLVMType(type), node.getName());
            Builder.CreateStore(value, variable);
            setNamedValue(node.getName(), variable);
        }
        NamedNullableTypes[node.getName()] = type;
        if (node.getInitializer()) {
            narrowAfterAssignment(node.getName(), *node.getInitializer());
        }
        return value;
    }

    if (const auto* classType = dynamic_cast<const ClassTypeAST*>(node.getType())) {
        auto objectClass = Classes.find(classType->getName());
        if (objectClass == Classes.end()) {
            return logError(("Unknown type '" + classType->getName() + "'").c_str());
        }
        llvm::Value* object = codegenObjectValue(*node.getInitializer(), objectClass->second);
        if (!object) {
            return nullptr;
        }
        llvm::AllocaInst* variableAlloca = createObjectVariable(node.getName());
        storeObject(variableAlloca, object);
        setNamedValue(node.getName(), variableAlloca);
        NamedClasses[node.getName()] = objectClass->first;
        return object;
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
        initValue = primitiveType && primitiveType->getKind() == PrimitiveTypeAST::STR
            ? createStrLiteral("")
            : llvm::Constant::getNullValue(variableType);
    }

    Builder.CreateStore(initValue, variableAlloca);
    setNamedValue(node.getName(), variableAlloca);
    if (primitiveType) {
        setNamedPrimitiveKind(node.getName(), primitiveType->getKind());
    }
    return initValue;
}

// `name = value;` stores into a local variable or parameter, or else a field
// of the current class; `object.name = value;` into a field of an object, or
// a static field when `object` names a class.
llvm::Value* CodeGenerator::visit(AssignmentStmtAST& node) {
    const std::string& name = node.getName();
    llvm::Value* target = nullptr;
    const ClassInfo* targetClass = nullptr; // the class of the object a place for objects holds
    PrimitiveTypeAST::PrimitiveKind variableKind = PrimitiveTypeAST::VOID;
    std::optional<ValueType> nullableTarget; // the type of a place of a nullable type
    llvm::Value* ownedOwner = nullptr; // released once the value is stored
    if (ExprAST* operand = node.getObject()) {
        const ClassInfo* owner = nullptr;
        llvm::Value* object = nullptr;
        bool owned = false;
        if (!codegenMemberOwner(*operand, owner, object, owned)) {
            return nullptr;
        }
        ownedOwner = owned ? object : nullptr;
        const ClassInfo::Field* field = object ? findInstanceField(*owner, name) : findStaticField(owner->name, name);
        if (!field) {
            return nullptr;
        }
        target = object ? instanceFieldPointer(object, field->owner->name + "." + name, *field) : field->global;
        targetClass = field->objectClass;
        variableKind = field->kind;
        if (field->nullable) {
            nullableTarget = fieldValueType(*field);
        }
    } else if (llvm::AllocaInst* variable = getNamedValue(name)) {
        target = variable;
        targetClass = findObjectVariable(name);
        nullableTarget = nullableVariableType(name);
        if (!targetClass && !nullableTarget && !getNamedPrimitiveKind(name, variableKind)) {
            return logError("Assignment to a variable that is not a primitive value");
        }
    } else if (const ClassInfo::Field* field = findField(name)) {
        if (!checkAccess(*field->owner, field->access, "Field '" + field->owner->name + "." + name + "'")) {
            return nullptr;
        }
        target = fieldPointer(name, *field);
        if (!target) {
            return nullptr;
        }
        targetClass = field->objectClass;
        variableKind = field->kind;
        if (field->nullable) {
            nullableTarget = fieldValueType(*field);
        }
    } else {
        return logError(("Assignment to unknown variable '" + name + "'").c_str());
    }

    llvm::Value* assignedValue = nullptr;
    if (nullableTarget) {
        assignedValue = codegenNullableValue(*node.getValue(), *nullableTarget);
    } else if (targetClass) {
        assignedValue = codegenObjectValue(*node.getValue(), *targetClass);
    } else {
        assignedValue = codegenWithExpectedType(*node.getValue(), variableKind);
        if (assignedValue) {
            assignedValue = convertImplicitly(assignedValue, variableKind);
        }
    }
    if (!assignedValue) {
        return nullptr;
    }

    if (targetClass) {
        storeObject(target, assignedValue);
    } else {
        Builder.CreateStore(assignedValue, target);
    }
    if (ownedOwner) {
        emitRelease(ownedOwner);
    }
    if (!node.getObject()) {
        narrowAfterAssignment(name, *node.getValue());
    }
    return assignedValue;
}

// A block ends the scope of the variables declared in it.
llvm::Value* CodeGenerator::visit(BlockStmtAST& node) {
    VariableScopeGuard scope(*this);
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

// The printf format (without a newline) and arguments that print `value`
// the way DefaultLogger.log shows it. Returns false for values it can't
// show, such as arrays.
bool CodeGenerator::getPrintfArguments(llvm::Value* value, std::string& format, std::vector<llvm::Value*>& arguments) {
    llvm::Type* type = value->getType();
    PrimitiveTypeAST::PrimitiveKind primitiveKind;
    const bool hasPrimitiveKind = getValuePrimitiveKind(value, primitiveKind);
    llvm::Type* int32Type = llvm::Type::getInt32Ty(TheContext);

    if (hasPrimitiveKind && isFractionalPrimitiveKind(primitiveKind)) {
        llvm::Value* numerator = nullptr;
        llvm::Value* denominator = nullptr;
        if (!decomposeFractionValue(value, primitiveKind, numerator, denominator)) {
            return false;
        }
        format = "%d/%d";
        if (primitiveKind == PrimitiveTypeAST::FRACTIONAL32) {
            numerator = Builder.CreateSExt(numerator, int32Type, "fr32_num_i32");
            denominator = Builder.CreateSExt(denominator, int32Type, "fr32_den_i32");
        }
        arguments = {numerator, denominator};
        return true;
    }

    if (hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::STR) {
        format = "%s";
        arguments = {strBytes(Builder, value)};
        return true;
    }

    if (hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::CHAR) {
        auto [buffer, length] = encodeChar(value);
        Builder.CreateStore(Builder.getInt8(0), Builder.CreateGEP(Builder.getInt8Ty(), buffer, length));
        format = "%s";
        arguments = {buffer};
        return true;
    }

    if (type->isIntegerTy(32)) {
        const bool isUnsigned = hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::UINT32;
        format = isUnsigned ? "%u" : "%d";
        arguments = {value};
        return true;
    }

    if (type->isDoubleTy()) {
        format = "%f";
        arguments = {value};
        return true;
    }

    if (type->isFloatTy()) {
        format = "%f";
        arguments = {Builder.CreateFPExt(value, llvm::Type::getDoubleTy(TheContext), "f32todouble")};
        return true;
    }

    if (type->isIntegerTy(1)) {
        llvm::Value* trueString = Builder.CreateGlobalString("true");
        llvm::Value* falseString = Builder.CreateGlobalString("false");
        format = "%s";
        arguments = {Builder.CreateSelect(value, trueString, falseString, "boolstr")};
        return true;
    }

    if (type->isIntegerTy(8)) {
        const bool isUnsigned = hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::UINT8;
        format = isUnsigned ? "%u" : "%d";
        arguments = {isUnsigned ? Builder.CreateZExt(value, int32Type, "u8_to_i32") : Builder.CreateSExt(value, int32Type, "i8_to_i32")};
        return true;
    }

    if (type->isIntegerTy(16)) {
        const bool isUnsigned = hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::UINT16;
        format = isUnsigned ? "%u" : "%d";
        arguments = {isUnsigned ? Builder.CreateZExt(value, int32Type, "u16_to_i32") : Builder.CreateSExt(value, int32Type, "i16_to_i32")};
        return true;
    }

    if (type->isIntegerTy(64)) {
        const bool isUnsigned = hasPrimitiveKind && primitiveKind == PrimitiveTypeAST::UINT64;
        format = isUnsigned ? "%llu" : "%lld";
        arguments = {value};
        return true;
    }

    return false;
}

llvm::Value* CodeGenerator::visit(PrintStmtAST& node) {
    llvm::Value* value = node.getValue()->codegen(*this);
    if (!value) {
        return nullptr;
    }

    // Guard: arrays cannot be printed directly
    if (value->getType()->isArrayTy()) {
        return logError("DefaultLogger can't log an array; log its elements with array[i]");
    }

    std::string format;
    std::vector<llvm::Value*> arguments;
    if (!getPrintfArguments(value, format, arguments)) {
        return logError("DefaultLogger only logs primitive values and str");
    }

    // log and debug write to stdout; warn and error to stderr, after flushing
    // stdout so the two stay in order.
    switch (node.getLevel()) {
        case PrintStmtAST::LOG:
        case PrintStmtAST::DEBUG: {
            const std::string prefix = node.getLevel() == PrintStmtAST::DEBUG ? "DEBUG: " : "";
            arguments.insert(arguments.begin(), Builder.CreateGlobalString(prefix + format + "\n"));
            return Builder.CreateCall(getPrintfFunction(), arguments, "print");
        }
        case PrintStmtAST::WARN:
        case PrintStmtAST::ERROR: {
            llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
            llvm::Type* int32Type = llvm::Type::getInt32Ty(TheContext);
            llvm::FunctionCallee fflushFunction = TheModule->getOrInsertFunction(
                "fflush", llvm::FunctionType::get(int32Type, {pointerType}, false));
            Builder.CreateCall(fflushFunction, {llvm::ConstantPointerNull::get(llvm::PointerType::getUnqual(TheContext))});
            llvm::FunctionCallee dprintfFunction = TheModule->getOrInsertFunction(
                "dprintf", llvm::FunctionType::get(int32Type, {int32Type, pointerType}, true));
            const std::string prefix = node.getLevel() == PrintStmtAST::WARN ? "WARN: " : "ERROR: ";
            arguments.insert(arguments.begin(), {Builder.getInt32(2), Builder.CreateGlobalString(prefix + format + "\n")});
            return Builder.CreateCall(dprintfFunction, arguments, "print");
        }
    }
    return logError("Invalid log level");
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

    // Each branch knows what the condition shows about null. After the
    // statement, a variable is narrowed if it is at the end of every branch
    // that gets there.
    std::set<std::string> whenTrue, whenFalse;
    conditionNarrowing(*node.getCondition(), whenTrue, whenFalse);
    const std::set<std::string> before = NarrowedVariables;
    std::vector<std::set<std::string>> reachingMerge;

    // Each branch is a scope of its own, even without braces.
    Builder.SetInsertPoint(thenBlock);
    NarrowedVariables.insert(whenTrue.begin(), whenTrue.end());
    if (!codegenInScope(*node.getThenStmt())) {
        return nullptr;
    }
    if (!isCurrentBlockTerminated()) {
        Builder.CreateBr(mergeBlock);
        reachingMerge.push_back(NarrowedVariables);
    }

    NarrowedVariables = before;
    NarrowedVariables.insert(whenFalse.begin(), whenFalse.end());
    if (node.getElseStmt()) {
        Builder.SetInsertPoint(elseBlock);
        if (!codegenInScope(*node.getElseStmt())) {
            return nullptr;
        }
        if (!isCurrentBlockTerminated()) {
            Builder.CreateBr(mergeBlock);
            reachingMerge.push_back(NarrowedVariables);
        }
    } else {
        reachingMerge.push_back(NarrowedVariables);
    }

    NarrowedVariables = reachingMerge.empty() ? before : reachingMerge[0];
    for (const std::set<std::string>& branch : reachingMerge) {
        for (auto it = NarrowedVariables.begin(); it != NarrowedVariables.end();) {
            it = branch.count(*it) ? std::next(it) : NarrowedVariables.erase(it);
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
    ScopedPush<JumpTargets> targets(JumpTargetStack, JumpTargets{breakBlock, continueBlock, ObjectScopes.size()});
    return codegenInScope(body);
}

// Generates `statement` in a scope of its own, so variables it declares (even
// without braces, as in `if (c) i32 x = 1;`) end with it. Returns false on an
// error.
bool CodeGenerator::codegenInScope(StmtAST& statement) {
    VariableScopeGuard scope(*this);
    return statement.codegen(*this) || isCurrentBlockTerminated();
}

llvm::Value* CodeGenerator::visit(WhileStmtAST& node) {
    if (!CurrentFunction) {
        return logError("While statement outside of function");
    }

    llvm::BasicBlock* conditionBlock = llvm::BasicBlock::Create(TheContext, "while.cond", CurrentFunction);
    llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(TheContext, "while.body", CurrentFunction);
    llvm::BasicBlock* exitBlock = llvm::BasicBlock::Create(TheContext, "while.end", CurrentFunction);

    Builder.CreateBr(conditionBlock);

    NarrowingScope narrowing(*this, {node.getBody()});
    std::set<std::string> whenTrue;
    conditionNarrowing(*node.getCondition(), whenTrue, narrowing.after);
    if (loopBreaksOut(*node.getBody())) {
        narrowing.after.clear();
    }

    Builder.SetInsertPoint(conditionBlock);
    llvm::Value* conditionValue = codegenCondition(*node.getCondition(), "While");
    if (!conditionValue) {
        return nullptr;
    }
    Builder.CreateCondBr(conditionValue, bodyBlock, exitBlock);

    Builder.SetInsertPoint(bodyBlock);
    NarrowedVariables.insert(whenTrue.begin(), whenTrue.end());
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

    NarrowingScope narrowing(*this, {node.getBody()});
    std::set<std::string> whenTrue;
    conditionNarrowing(*node.getCondition(), whenTrue, narrowing.after);
    if (loopBreaksOut(*node.getBody())) {
        narrowing.after.clear();
    }
    const std::set<std::string> loopStart = NarrowedVariables;

    Builder.SetInsertPoint(bodyBlock);
    if (!codegenLoopBody(*node.getBody(), exitBlock, conditionBlock)) {
        return nullptr;
    }
    if (!isCurrentBlockTerminated()) {
        Builder.CreateBr(conditionBlock);
    }

    // A `continue` gets here as well as the end of the body: only what
    // holds on every pass is known.
    NarrowedVariables = loopStart;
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

    NarrowingScope narrowing(*this, {node.getBody(), node.getUpdate()});
    std::set<std::string> whenTrue;
    if (node.getCondition()) {
        conditionNarrowing(*node.getCondition(), whenTrue, narrowing.after);
    }
    if (loopBreaksOut(*node.getBody())) {
        narrowing.after.clear();
    }
    const std::set<std::string> loopStart = NarrowedVariables;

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
    NarrowedVariables.insert(whenTrue.begin(), whenTrue.end());
    if (!codegenLoopBody(*node.getBody(), exitBlock, stepBlock)) {
        return nullptr;
    }
    if (!isCurrentBlockTerminated()) {
        Builder.CreateBr(stepBlock);
    }

    // A `continue` gets here as well as the end of the body: the body
    // started with what the condition showed, minus what it assigns.
    NarrowedVariables = loopStart;
    const std::set<std::string> assignedInBody = assignedVariables(*node.getBody());
    for (const std::string& name : whenTrue) {
        if (!assignedInBody.count(name)) {
            NarrowedVariables.insert(name);
        }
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
    NarrowingScope narrowing(*this, {node.getBody()});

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
// over the characters of a `str`.
llvm::Value* CodeGenerator::visit(ForEachStmtAST& node) {
    if (!CurrentFunction) {
        return logError("For-each statement outside of function");
    }
    NarrowingScope narrowing(*this, {node.getBody()});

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

    // An array variable: its length is known at compile time, or read once
    // from a runtime-length array.
    if (const auto* identifier = dynamic_cast<const IdentifierExprAST*>(node.getIterable())) {
        auto runtimeArray = NamedRuntimeArrayElementKinds.find(identifier->getName());
        if (runtimeArray != NamedRuntimeArrayElementKinds.end()) {
            llvm::AllocaInst* array = getNamedValue(identifier->getName());
            const PrimitiveTypeAST::PrimitiveKind elementKind = runtimeArray->second;
            llvm::Value* length = Builder.CreateLoad(indexType, Builder.CreateStructGEP(getRuntimeArrayType(), array, 0), "foreach.length");
            llvm::Value* elements = Builder.CreateLoad(Builder.getPtrTy(), Builder.CreateStructGEP(getRuntimeArrayType(), array, 1), "foreach.elements");
            auto elementAt = [&](llvm::Value* index) -> llvm::Value* {
                llvm::Type* elementType = getLLVMType(elementKind);
                llvm::Value* element = Builder.CreateLoad(elementType, Builder.CreateGEP(elementType, elements, index), "foreach.elem");
                return convertElement(element, elementKind);
            };
            return codegenCountingLoop(node.getName(), variableType, kind, zero, length, false, true,
                                       elementAt, *node.getBody());
        }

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

    // Counts characters, while a byte offset walks the UTF-8 once.
    llvm::Value* length = strLength(Builder, iterable);
    llvm::Value* bytes = strBytes(Builder, iterable);
    llvm::AllocaInst* offsetAlloca = createEntryBlockAlloca(CurrentFunction, indexType, node.getName() + ".offset");
    Builder.CreateStore(zero, offsetAlloca);
    auto charAt = [&](llvm::Value*) -> llvm::Value* {
        llvm::Value* offset = Builder.CreateLoad(indexType, offsetAlloca, "foreach.offset");
        llvm::Value* position = Builder.CreateGEP(Builder.getInt8Ty(), bytes, offset, "foreach.char.ptr");
        llvm::Value* character = Builder.CreateCall(getUtf8DecodeFunction(), {position}, "foreach.char");
        llvm::Value* lead = Builder.CreateLoad(Builder.getInt8Ty(), position, "foreach.lead");
        Builder.CreateStore(Builder.CreateAdd(offset, emitUtf8SequenceLength(Builder, lead)), offsetAlloca);
        return convertElement(character, PrimitiveTypeAST::CHAR);
    };
    return codegenCountingLoop(node.getName(), variableType, kind, zero, length, false, true,
                               charAt, *node.getBody());
}

llvm::Value* CodeGenerator::visit(SwitchStmtAST& node) {
    if (!CurrentFunction) {
        return logError("Switch statement outside of function");
    }
    NarrowingScope narrowing(*this, {&node});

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
                llvm::Value* comparison = Builder.CreateCall(strcmpFunction, {strBytes(Builder, subject), strBytes(Builder, labelValue)}, "switch.strcmp");
                llvm::Value* matches = Builder.CreateICmpEQ(comparison, zero, "switch.streq");
                llvm::BasicBlock* nextTest = llvm::BasicBlock::Create(TheContext, "switch.next", CurrentFunction);
                Builder.CreateCondBr(matches, sectionBlocks[i], nextTest);
                Builder.SetInsertPoint(nextTest);
            }
        }
        Builder.CreateBr(defaultBlock);
    }

    // Emit the sections in source order; one without `break` falls through.
    // The sections share one scope, which ends with the switch.
    ScopedPush<JumpTargets> targets(JumpTargetStack, JumpTargets{endBlock, nullptr, ObjectScopes.size()});
    VariableScopeGuard scope(*this);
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
    releaseObjectScopes(JumpTargetStack.back().objectScopeDepth);
    return Builder.CreateBr(JumpTargetStack.back().breakBlock);
}

llvm::Value* CodeGenerator::visit(ContinueStmtAST&) {
    for (auto it = JumpTargetStack.rbegin(); it != JumpTargetStack.rend(); ++it) {
        if (it->continueBlock) {
            releaseObjectScopes(it->objectScopeDepth);
            return Builder.CreateBr(it->continueBlock);
        }
    }
    return logError("'continue' outside of a loop");
}

// `return;` and `return value;`, checked against the method's return type.
llvm::Value* CodeGenerator::visit(ReturnStmtAST& node) {
    if (CurrentReturnNullable) {
        if (!node.getValue()) {
            return logError(("A method returning " + valueTypeName(*CurrentReturnNullable) + " must return a value").c_str());
        }
        llvm::Value* value = codegenNullableValue(*node.getValue(), *CurrentReturnNullable);
        if (!value) {
            return nullptr;
        }
        releaseObjectScopes(0);
        return Builder.CreateRet(value);
    }
    if (CurrentReturnClass) {
        if (!node.getValue()) {
            return logError(("A method returning " + CurrentReturnClass->name + " must return a value").c_str());
        }
        llvm::Value* object = codegenObjectValue(*node.getValue(), *CurrentReturnClass);
        if (!object) {
            return nullptr;
        }
        releaseObjectScopes(0);
        return Builder.CreateRet(object); // the caller owns the result
    }
    if (!CurrentReturnKind) {
        return logError("'return' outside of a method");
    }
    const PrimitiveTypeAST::PrimitiveKind kind = *CurrentReturnKind;
    if (kind == PrimitiveTypeAST::VOID) {
        if (node.getValue()) {
            return logError("A void method can't return a value");
        }
        releaseObjectScopes(0);
        return Builder.CreateRetVoid();
    }
    if (!node.getValue()) {
        return logError(("A method returning " + getPrimitiveTypeName(kind) + " must return a value").c_str());
    }

    llvm::Value* value = codegenWithExpectedType(*node.getValue(), kind);
    if (!value) {
        return nullptr;
    }
    value = convertImplicitly(value, kind);
    if (!value) {
        return nullptr;
    }
    releaseObjectScopes(0);
    return Builder.CreateRet(value);
}

llvm::Value* CodeGenerator::visit(CallExprAST& node) {
    return codegenCall(node, true);
}

llvm::Value* CodeGenerator::visit(CallStmtAST& node) {
    return codegenCall(node.getCall(), false);
}

// A call `name(args)` of a method of the current class, on the current
// object unless the method is static, `receiver.name(args)` of a method of an
// object, or `ClassName.name(args)` of a static method of any class. Each
// argument converts to its parameter's type like an assignment. A call that
// returns an object is only generated with `objectAllowed` (see
// codegenObjectValue), or as a statement, which discards its result.
llvm::Value* CodeGenerator::codegenCall(CallExprAST& node, bool valueUsed, bool objectAllowed, bool nullableAllowed) {
    if (node.getName()[0] == '~') {
        return codegenDestructorCall(node, valueUsed);
    }
    // System.collectCycles(): a cycle collection now.
    if (const auto* system = dynamic_cast<const IdentifierExprAST*>(node.getReceiver());
        system && system->getName() == "System" && !getNamedValue("System") && !Classes.count("System")) {
        if (node.getName() != "collectCycles") {
            return logError(("System has no method '" + node.getName() + "'; so far it only has collectCycles()").c_str());
        }
        if (!node.getArgs().empty()) {
            return logError("System.collectCycles() takes no arguments");
        }
        if (valueUsed) {
            return logError("System.collectCycles() returns void, so its call has no value");
        }
        return Builder.CreateCall(getCollectCyclesFunction());
    }
    const ClassInfo* owner = CurrentClass;
    llvm::Value* object = CurrentThis;
    bool throughClass = false;
    bool ownsObject = false; // a receiver that only this call holds, released after it
    if (ExprAST* receiver = node.getReceiver()) {
        if (!codegenMemberOwner(*receiver, owner, object, ownsObject)) {
            return nullptr;
        }
        throughClass = object == nullptr;
    }
    if (!owner) {
        return logError(("Call of '" + node.getName() + "' outside of a class").c_str());
    }
    const std::vector<const ClassInfo::Method*> overloads = lookupMethods(*owner, node.getName());
    if (overloads.empty()) {
        return logError(("Class '" + owner->name + "' has no method '" + node.getName() + "'").c_str());
    }
    std::vector<llvm::Value*> argumentValues;
    const ClassInfo::Method* method = codegenOverloadArguments(
        "method '" + owner->name + "." + node.getName() + "'", overloads,
        [&](const ClassInfo::Method& overload) { return describeSignature(overload.owner->name + "." + node.getName(), overload); },
        node.getArgs(), argumentValues);
    if (!method) {
        return nullptr;
    }

    const std::string methodName = method->owner->name + "." + node.getName();
    if (!checkAccess(*method->owner, method->access(), "Method '" + methodName + "'")) {
        return nullptr;
    }
    const bool isStatic = method->isStatic();
    if (isStatic && node.getReceiver() && !throughClass) {
        return logError(("Method '" + methodName + "' is static, so it is called through its class: "
                         + methodName + "(...)").c_str());
    }
    if (!isStatic && throughClass) {
        return logError(("Method '" + methodName + "' is not static, so it needs an object").c_str());
    }
    if (!isStatic && !object) {
        return logError(("Method '" + methodName + "' is not static, so " + codeWithoutObject() + " can't call it").c_str());
    }

    const ValueType result = valueTypeOf(method->ast->getReturnType());
    const ClassInfo* returnClass = result.objectClass;
    const bool returnsVoid = !returnClass && result.kind == PrimitiveTypeAST::VOID;
    if (valueUsed && returnsVoid) {
        return logError(("Method '" + methodName + "' returns void, so its call has no value").c_str());
    }
    if (valueUsed && result.nullable && !nullableAllowed) {
        return logError(mayBeNull("The result of '" + methodName + "'").c_str());
    }
    if (valueUsed && returnClass && !objectAllowed && !result.nullable) {
        return reportObjectValue("The result of '" + methodName + "'", *returnClass);
    }

    std::vector<llvm::Value*> arguments;
    if (!isStatic) {
        arguments.push_back(object);
    }
    arguments.insert(arguments.end(), argumentValues.begin(), argumentValues.end());

    // A method called on another object than `this`, of a class with a
    // destructor, aborts if the object was destroyed by an explicit
    // destructor call. While its destructors run, it can still be used.
    const auto* receiver = node.getReceiver();
    if (!isStatic && receiver && !dynamic_cast<const ThisExprAST*>(receiver) && !dynamic_cast<const SuperExprAST*>(receiver)
        && owner->stateIndex >= 0) {
        llvm::Value* state = Builder.CreateLoad(Builder.getInt8Ty(), destructionStatePointer(*owner, object), "state");
        emitRuntimeCheck(Builder.CreateICmpEQ(state, Builder.getInt8(Destroyed)),
                         "Method '" + methodName + "' called on an object that was already destroyed");
    }

    // Object's typeName(): the name in the vtable of the object's class.
    if (method == &Classes.at("Object").methods.at("typeName")[0]) {
        llvm::Value* vtable = loadVtable(object);
        llvm::Value* name = Builder.CreateLoad(Builder.getPtrTy(), Builder.CreateConstInBoundsGEP1_32(Builder.getPtrTy(), vtable, NameSlot),
                                               "typeName");
        setValuePrimitiveKind(name, PrimitiveTypeAST::STR);
        if (ownsObject) {
            emitRelease(object);
        }
        return name;
    }

    // An instance method runs the implementation of the object's class, from
    // its vtable. A final method, a method of a final class, and a method
    // called through `super` have only one.
    llvm::Value* callee = method->function;
    const bool throughSuper = dynamic_cast<SuperExprAST*>(node.getReceiver()) != nullptr;
    if (!isStatic && !throughSuper && !method->ast->getIsFinal() && !owner->isFinal && !method->isInstance) {
        llvm::Value* vtable = loadVtable(object);
        llvm::Value* entry = Builder.CreateConstInBoundsGEP1_32(Builder.getPtrTy(), vtable, method->slot);
        callee = Builder.CreateLoad(Builder.getPtrTy(), entry, node.getName() + ".impl");
    }
    llvm::CallInst* call = Builder.CreateCall(method->function->getFunctionType(), callee, arguments);
    if (ownsObject) {
        emitRelease(object);
    }
    if (returnClass && !valueUsed) {
        emitRelease(call); // a discarded result: the call returned the caller's reference
    }
    if (!returnsVoid) {
        call->setName(node.getName() + ".result");
        if (!returnClass && !result.nullable) {
            setValuePrimitiveKind(call, result.kind);
        }
    }
    return call;
}

// Generates the arguments of a call for the parameters `params`, appending
// them to `arguments`. Each argument converts to its parameter's type like an
// assignment. `callee` names what is called in error messages.
bool CodeGenerator::codegenArguments(const std::string& callee,
                                     const std::vector<std::unique_ptr<TypedIdentifierAST>>& params,
                                     const std::vector<std::unique_ptr<ExprAST>>& args,
                                     std::vector<llvm::Value*>& arguments) {
    if (args.size() != params.size()) {
        logError((callee + " takes " + std::to_string(params.size()) + " argument(s), but "
                  + std::to_string(args.size()) + " were given").c_str());
        return false;
    }
    for (size_t i = 0; i < params.size(); ++i) {
        if (dynamic_cast<const NullableTypeAST*>(params[i]->getType())) {
            llvm::Value* argument = codegenNullableValue(*args[i], valueTypeOf(params[i]->getType()));
            if (!argument) {
                return false;
            }
            arguments.push_back(argument);
            continue;
        }
        if (const ClassInfo* paramClass = classOfType(params[i]->getType())) {
            llvm::Value* object = codegenObjectValue(*args[i], *paramClass);
            if (!object) {
                return false;
            }
            arguments.push_back(object);
            continue;
        }
        const PrimitiveTypeAST* paramType = getPrimitiveType(params[i]->getType());
        if (!paramType) {
            logError((callee + " takes an array, and arrays can't be passed yet").c_str());
            return false;
        }
        const PrimitiveTypeAST::PrimitiveKind kind = paramType->getKind();
        llvm::Value* argument = codegenWithExpectedType(*args[i], kind);
        if (!argument) {
            return false;
        }
        argument = convertImplicitly(argument, kind);
        if (!argument) {
            return false;
        }
        arguments.push_back(argument);
    }
    return true;
}

// Picks the overload of `candidates` that a call with `args` runs, and
// generates its arguments into `arguments`. `what` names the overloads in
// error messages ("method 'C.f'"), and `signature` one of them ("C.f(i32)").
//
// Only the candidates with as many parameters as there are arguments count.
// A single one is called like any method: each argument converts to its
// parameter's type, or the conversion's error is reported. Among several,
// the one whose parameter types the arguments have exactly wins; otherwise
// the ones each argument reaches with at most one lossless widening (an
// object of a subclass, for a class) remain. A constant argument has its
// default type (i32, f64, ...), and also reaches every type its value fits.
// Of those, the most specific one wins: the one whose parameter types each
// reach those of every other one, as f(i32) beats f(f64) for an i16. Without
// a single most specific one the call is ambiguous, never a silent choice.
//
// The arguments are generated once, in order, before the choice; constants,
// which have no effects, are generated after it with the parameter's type.
const CodeGenerator::ClassInfo::Method* CodeGenerator::codegenOverloadArguments(
    const std::string& what, const std::vector<const ClassInfo::Method*>& candidates,
    const std::function<std::string(const ClassInfo::Method&)>& signature,
    const std::vector<std::unique_ptr<ExprAST>>& args, std::vector<llvm::Value*>& arguments) {
    std::vector<const ClassInfo::Method*> sized;
    for (const ClassInfo::Method* candidate : candidates) {
        if (candidate->params().size() == args.size()) {
            sized.push_back(candidate);
        }
    }
    if (sized.empty() && candidates.size() == 1) {
        sized = candidates; // reports the number of arguments it takes
    }
    if (sized.size() == 1 && !sized[0]->isGeneric()) {
        const std::string callee = static_cast<char>(std::toupper(static_cast<unsigned char>(what[0]))) + what.substr(1);
        return codegenArguments(callee, sized[0]->params(), args, arguments) ? sized[0] : nullptr;
    }
    if (sized.empty()) {
        logError(("No overload of " + what + " takes " + std::to_string(args.size()) + " argument(s)").c_str());
        return nullptr;
    }

    // What each argument is: an object, a constant, or a primitive value,
    // which may be null; or null itself.
    struct Argument {
        const ClassInfo* objectClass = nullptr;
        std::optional<ConstantValue> constant;
        llvm::Value* value = nullptr;
        PrimitiveTypeAST::PrimitiveKind kind = PrimitiveTypeAST::VOID;
        bool nullable = false;
        bool isNull = false;
    };
    std::vector<Argument> typed(args.size());
    std::string argumentTypes;
    for (size_t i = 0; i < args.size(); ++i) {
        Argument& argument = typed[i];
        if (isNullLiteral(args[i].get())) {
            argument.isNull = true;
            argumentTypes += (i ? ", " : "") + std::string("null");
            continue;
        }
        if (std::optional<ValueType> nullable = nullableTypeOfExpr(*args[i])) {
            argument.objectClass = nullable->objectClass;
            argument.kind = nullable->kind;
            argument.nullable = true;
            argument.value = codegenNullableValue(*args[i], *nullable);
            if (!argument.value) {
                return nullptr;
            }
            argumentTypes += (i ? ", " : "") + valueTypeName(*nullable);
            continue;
        }
        const ConstantResult constant = evaluateConstantExpression(*args[i]);
        if (constant.state == ConstantResult::Error) {
            logError(constant.error.c_str());
            return nullptr;
        }
        if (constant.state == ConstantResult::Value) {
            argument.constant = constant.value;
            argument.kind = defaultConstantKind(constant.value);
        } else if ((argument.objectClass = objectClassOf(*args[i]))) {
            argument.value = codegenObjectValue(*args[i], *argument.objectClass);
        } else if (auto* newExpr = dynamic_cast<NewExprAST*>(args[i].get())) {
            codegenNew(*newExpr); // reports the unknown class
            return nullptr;
        } else {
            argument.value = args[i]->codegen(*this);
            if (argument.value) {
                argument.kind = inferPrimitiveKind(argument.value);
            }
        }
        if (!argument.constant && !argument.value) {
            return nullptr;
        }
        argumentTypes += (i ? ", " : "") + (argument.objectClass ? argument.objectClass->name : getPrimitiveTypeName(argument.kind));
    }

    // A generic method is the only candidate (see declareClassMembers): the
    // types of the arguments tell its type arguments, and so the instance to
    // call.
    if (sized.size() == 1 && sized[0]->isGeneric()) {
        std::vector<InferenceArgument> inference(args.size());
        for (size_t i = 0; i < args.size(); ++i) {
            const Argument& argument = typed[i];
            if (argument.isNull) {
                continue;
            }
            ValueType type;
            type.objectClass = argument.objectClass;
            type.kind = argument.kind;
            type.nullable = argument.nullable;
            inference[i].type = typeOfValue(type);
            inference[i].isConstant = argument.constant.has_value();
        }
        std::vector<std::unique_ptr<TypeAST>> typeArguments;
        if (inferTypeArguments(*sized[0], inference, typeArguments, true) != Inference::Inferred) {
            return nullptr;
        }
        const ClassInfo::Method* instance = instantiateGenericMethod(*sized[0], typeArguments);
        if (!instance) {
            return nullptr;
        }
        sized = {instance};
    }

    // How well each argument matches a parameter: 0 exactly, 1 with a
    // widening, -1 not at all.
    auto match = [&](const Argument& argument, const TypeAST* type) {
        // A T? parameter takes null, a T? of a type that reaches T, and a
        // value that reaches T, which then becomes a T? (a widening).
        const bool nullableParameter = dynamic_cast<const NullableTypeAST*>(type) != nullptr;
        if (argument.isNull || argument.nullable) {
            if (!nullableParameter) {
                return -1;
            }
            if (argument.isNull) {
                return 0;
            }
        }
        if (nullableParameter) {
            type = static_cast<const NullableTypeAST*>(type)->getInner();
        }
        const int wrapped = nullableParameter && !argument.nullable ? 1 : 0;
        if (const ClassInfo* parameterClass = classOfType(type)) {
            if (!argument.objectClass || !isSubclassOf(argument.objectClass, *parameterClass)) {
                return -1;
            }
            return argument.objectClass == parameterClass ? wrapped : 1;
        }
        const PrimitiveTypeAST* parameterType = getPrimitiveType(type);
        if (argument.objectClass || !parameterType) {
            return -1;
        }
        const PrimitiveTypeAST::PrimitiveKind kind = parameterType->getKind();
        if (argument.kind == kind) {
            return wrapped;
        }
        if (argument.nullable && (argument.kind == PrimitiveTypeAST::STR || kind == PrimitiveTypeAST::STR)) {
            return -1;
        }
        if (argument.constant) {
            return constantFitsKind(*argument.constant, kind, false, nullptr) ? 1 : -1;
        }
        return isLosslessWidening(argument.kind, kind) ? 1 : -1;
    };
    std::vector<const ClassInfo::Method*> exact;
    std::vector<const ClassInfo::Method*> widened;
    for (const ClassInfo::Method* candidate : sized) {
        int worst = 0;
        for (size_t i = 0; i < args.size() && worst >= 0; ++i) {
            const int quality = match(typed[i], candidate->params()[i]->getType());
            worst = quality < 0 ? -1 : std::max(worst, quality);
        }
        if (worst == 0) {
            exact.push_back(candidate);
        } else if (worst == 1) {
            widened.push_back(candidate);
        }
    }
    // Whether every parameter type of `a` reaches that of `b`.
    auto atLeastAsSpecific = [&](const ClassInfo::Method* a, const ClassInfo::Method* b) {
        for (size_t i = 0; i < args.size(); ++i) {
            const TypeAST* from = a->params()[i]->getType();
            const TypeAST* to = b->params()[i]->getType();
            // T reaches T?, and T? reaches U? when T reaches U.
            const auto* nullableFrom = dynamic_cast<const NullableTypeAST*>(from);
            const auto* nullableTo = dynamic_cast<const NullableTypeAST*>(to);
            if (nullableFrom && !nullableTo) {
                return false;
            }
            from = nullableFrom ? nullableFrom->getInner() : from;
            to = nullableTo ? nullableTo->getInner() : to;
            const ClassInfo* fromClass = classOfType(from);
            const ClassInfo* toClass = classOfType(to);
            const PrimitiveTypeAST* fromType = getPrimitiveType(from);
            const PrimitiveTypeAST* toType = getPrimitiveType(to);
            const bool reaches = fromClass || toClass ? fromClass && toClass && isSubclassOf(fromClass, *toClass)
                                                      : fromType && toType && isLosslessWidening(fromType->getKind(), toType->getKind());
            if (!reaches) {
                return false;
            }
        }
        return true;
    };
    std::vector<const ClassInfo::Method*> chosen = exact.empty() ? widened : exact;
    for (const ClassInfo::Method* candidate : chosen) {
        const bool mostSpecific = std::all_of(chosen.begin(), chosen.end(), [&](const ClassInfo::Method* other) {
            return other == candidate || atLeastAsSpecific(candidate, other);
        });
        if (mostSpecific) {
            chosen = {candidate};
            break;
        }
    }
    if (chosen.size() != 1) {
        if (chosen.empty()) {
            logError(("No overload of " + what + " takes arguments of types (" + argumentTypes + ")").c_str());
            return nullptr;
        }
        std::string names;
        for (size_t i = 0; i < chosen.size(); ++i) {
            names += std::string(i == 0 ? "" : i + 1 == chosen.size() ? " and " : ", ") + "'" + signature(*chosen[i]) + "'";
        }
        logError(("The call of " + what + " with arguments of types (" + argumentTypes + ") is ambiguous: "
                  + names + " fit, and none of them is the most specific").c_str());
        return nullptr;
    }

    const ClassInfo::Method* method = chosen[0];
    for (size_t i = 0; i < args.size(); ++i) {
        const Argument& argument = typed[i];
        const TypeAST* parameterType = method->params()[i]->getType();
        const ValueType parameter = valueTypeOf(parameterType);
        if (argument.isNull) {
            arguments.push_back(nullValue(parameter));
            continue;
        }
        if (argument.objectClass) {
            arguments.push_back(argument.value); // an object of a subclass is also one of the superclass, and T? has T's form
            continue;
        }
        if (argument.nullable) {
            ValueType from = parameter;
            from.kind = argument.kind;
            llvm::Value* value = convertNullable(argument.value, from, parameter);
            if (!value) {
                return nullptr;
            }
            arguments.push_back(value);
            continue;
        }
        const PrimitiveTypeAST::PrimitiveKind kind = parameter.kind;
        llvm::Value* value = argument.constant ? materializeConstant(*argument.constant, kind, false)
                                               : convertImplicitly(argument.value, kind);
        if (!value) {
            return nullptr;
        }
        arguments.push_back(parameter.nullable ? wrapNullable(value, parameter) : value);
    }
    return method;
}

// Generates the body of a method declared by declareClassMembers.
llvm::Value* CodeGenerator::visit(MethodImplAST& node) {
    if (CurrentClass && CurrentClass->methods.count(node.getName())) {
        for (const ClassInfo::Method& method : CurrentClass->methods.at(node.getName())) {
            if (method.ast == &node) {
                return codegenMethodBody(node, method.function);
            }
        }
    }
    return logError("Method outside of a class");
}

// Generates the body of `node` into the declared `function`. The first LLVM
// parameter of an instance method is the object it runs on. A constructor
// passes its class's `fieldInitializer`, which runs before the body.
llvm::Value* CodeGenerator::codegenMethodBody(MethodImplAST& node, llvm::Function* function, llvm::Function* fieldInitializer) {
    const ValueType result = valueTypeOf(node.getReturnType());
    const ClassInfo* returnClass = result.nullable ? nullptr : result.objectClass;
    std::optional<PrimitiveTypeAST::PrimitiveKind> returnKind;
    if (!returnClass && !result.nullable) {
        returnKind = result.kind;
    }

    llvm::BasicBlock* entryBlock = llvm::BasicBlock::Create(TheContext, "entry", function);
    Builder.SetInsertPoint(entryBlock);

    // Each method starts with only its parameters in scope; the guards restore
    // the enclosing state on every return.
    VariableScopeGuard scopeGuard(*this, true);
    ScopedValue<llvm::Function*> functionGuard(CurrentFunction, function);
    ScopedValue<llvm::Value*> thisGuard(CurrentThis, node.getIsStatic() ? nullptr : function->getArg(0));
    ScopedValue<std::optional<PrimitiveTypeAST::PrimitiveKind>> returnGuard(CurrentReturnKind, returnKind);
    ScopedValue<const ClassInfo*> returnClassGuard(CurrentReturnClass, returnClass);
    ScopedValue<std::optional<ValueType>> returnNullableGuard(CurrentReturnNullable,
                                                              result.nullable ? std::optional<ValueType>(result) : std::nullopt);

    auto argumentIterator = function->arg_begin();
    if (CurrentThis) {
        argumentIterator->setName("this");
        ++argumentIterator;
    }
    for (const auto& parameter : node.getParams()) {
        argumentIterator->setName(parameter->getName());
        llvm::AllocaInst* parameterAlloca = createEntryBlockAlloca(function, argumentIterator->getType(), parameter->getName());
        Builder.CreateStore(argumentIterator, parameterAlloca);
        setNamedValue(parameter->getName(), parameterAlloca);
        if (const auto* arrayType = dynamic_cast<const ArrayTypeAST*>(parameter->getType())) {
            NamedRuntimeArrayElementKinds[parameter->getName()] = getPrimitiveType(arrayType->getElementType())->getKind();
        } else if (dynamic_cast<const NullableTypeAST*>(parameter->getType())) {
            const ValueType type = valueTypeOf(parameter->getType());
            NamedNullableTypes[parameter->getName()] = type;
            if (type.objectClass) {
                NamedClasses[parameter->getName()] = type.objectClass->name;
                ObjectScopes.back().push_back(parameterAlloca);
            }
        } else if (const ClassInfo* parameterClass = classOfType(parameter->getType())) {
            NamedClasses[parameter->getName()] = parameterClass->name;
            ObjectScopes.back().push_back(parameterAlloca); // the caller passes its reference: see codegenArguments
        } else {
            setNamedPrimitiveKind(parameter->getName(), getPrimitiveType(parameter->getType())->getKind());
        }
        ++argumentIterator;
    }
    // A constructor starts with the superclass's constructor, then the field
    // initializers.
    size_t firstStatement = 0;
    if (fieldInitializer) {
        const auto* superCall = node.getBody().empty() ? nullptr : dynamic_cast<const SuperCallStmtAST*>(node.getBody()[0].get());
        firstStatement = superCall ? 1 : 0;
        if (!codegenSuperConstructorCall(*CurrentClass, superCall, false)) {
            return nullptr;
        }
        Builder.CreateCall(fieldInitializer, {CurrentThis});
    }

    for (size_t i = firstStatement; i < node.getBody().size(); ++i) {
        const auto& statement = node.getBody()[i];
        if (!statement->codegen(*this) && !isCurrentBlockTerminated()) {
            return nullptr;
        }

        if (isCurrentBlockTerminated()) {
            break;
        }
    }

    if (!isCurrentBlockTerminated()) {
        llvm::BasicBlock* block = Builder.GetInsertBlock();
        if (returnKind == PrimitiveTypeAST::VOID) {
            releaseObjectScopes(0);
            Builder.CreateRetVoid();
        } else if (!isReachableFromEntry(block)) {
            Builder.CreateUnreachable(); // every path returned before it got here
        } else {
            return logError(("Method '" + CurrentClass->name + "." + node.getName()
                             + "' can reach its end without returning a value").c_str());
        }
    }

    if (llvm::verifyFunction(*function, &llvm::errs())) {
        return logError("Function verification failed");
    }

    return function;
}

// `new ClassName(args)` outside the places an object can go so far.
llvm::Value* CodeGenerator::visit(NewExprAST& node) {
    auto objectClass = Classes.find(node.getClassName());
    if (objectClass == Classes.end()) {
        return logError(("Unknown class '" + node.getClassName() + "'").c_str());
    }
    return reportObjectValue("'new " + node.getClassName() + "(...)'", objectClass->second);
}

// `new ClassName(args)`: allocates the object, then runs the constructor on
// it, which runs the field initializers before its body. Objects are never
// freed until reference counting exists.
llvm::Value* CodeGenerator::codegenNew(NewExprAST& node) {
    auto objectClass = Classes.find(node.getClassName());
    if (objectClass == Classes.end()) {
        return logError(("Unknown class '" + node.getClassName() + "'").c_str());
    }
    const ClassInfo& info = objectClass->second;
    if (info.isAbstract) {
        return logError(("Class '" + info.name + "' is abstract, so it can't be created with new").c_str());
    }

    // At least one byte, so that malloc only returns null when memory runs out.
    llvm::Value* size = Builder.CreateBinaryIntrinsic(llvm::Intrinsic::umax, llvm::ConstantExpr::getSizeOf(info.type),
                                                      Builder.getInt64(1));
    llvm::Value* object = Builder.CreateCall(getMallocFunction(), {size}, "new." + info.name);
    emitRuntimeCheck(Builder.CreateIsNull(object), "Out of memory for a new " + info.name);

    std::vector<llvm::Value*> arguments = {object};
    const ClassInfo::Method* constructor = codegenConstructorArguments(info, node.getArgs(), arguments);
    if (!constructor) {
        return nullptr;
    }
    initializeObjectHeader(info, object);
    if (info.zeroFields) {
        Builder.CreateCall(info.zeroFields, {object});
    }
    if (constructor->function) {
        Builder.CreateCall(constructor->function, arguments);
    }
    return object;
}

// Picks the constructor of class `info` for `args` and generates the
// arguments after `arguments[0]`, the object; reports an error if there is
// none, or it isn't accessible.
const CodeGenerator::ClassInfo::Method* CodeGenerator::codegenConstructorArguments(
    const ClassInfo& info, const std::vector<std::unique_ptr<ExprAST>>& args, std::vector<llvm::Value*>& arguments) {
    std::vector<const ClassInfo::Method*> candidates;
    for (const ClassInfo::Method& constructor : info.constructors) {
        candidates.push_back(&constructor);
    }
    const ClassInfo::Method* constructor = codegenOverloadArguments(
        "the constructor of class '" + info.name + "'", candidates,
        [&](const ClassInfo::Method& overload) { return describeSignature(info.name, overload); }, args, arguments);
    if (!constructor || !checkAccess(info, constructor->access(), "Constructor '" + describeSignature(info.name, *constructor) + "'")) {
        return nullptr;
    }
    return constructor;
}

// The header of a new object of class `info`, Object's fields: the pointer
// to the vtable of its class (see ClassInfo::vtableFunctions), and the
// reference count, 1 for the reference `new` gives, and the cycle
// collector's word (see CycleCollector.cpp). An object of a class with a
// destructor also starts Alive.
void CodeGenerator::initializeObjectHeader(const ClassInfo& info, llvm::Value* object) {
    llvm::StructType* header = Classes.at("Object").type;
    Builder.CreateStore(info.vtable, Builder.CreateStructGEP(header, object, 0, "vtable.ptr"));
    Builder.CreateStore(Builder.getInt64(1), Builder.CreateStructGEP(header, object, 1, "count.ptr"));
    Builder.CreateStore(Builder.getInt64(initialCycleWord(info)), Builder.CreateStructGEP(header, object, 2, "cycle.ptr"));
    if (info.stateIndex >= 0) {
        Builder.CreateStore(Builder.getInt8(Alive), destructionStatePointer(info, object));
    }
}

// The DestructionState of `object`, of class `info` (or a subclass), which
// has a destructor.
llvm::Value* CodeGenerator::destructionStatePointer(const ClassInfo& info, llvm::Value* object) {
    return Builder.CreateStructGEP(info.type, object, static_cast<unsigned>(info.stateIndex), "state.ptr");
}

// void bp.retain(ptr object): one more reference to the object, if there is
// one (a nullable value may be null).
llvm::Function* CodeGenerator::getRetainFunction() {
    auto* type = llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false);
    return getOrCreateRuntimeFunction("bp.retain", type, [&](llvm::Function* function, llvm::IRBuilder<>& b) {
        llvm::BasicBlock* countBlock = llvm::BasicBlock::Create(TheContext, "count", function);
        llvm::BasicBlock* doneBlock = llvm::BasicBlock::Create(TheContext, "done", function);
        b.CreateCondBr(b.CreateIsNull(function->getArg(0)), doneBlock, countBlock);

        b.SetInsertPoint(countBlock);
        llvm::Value* count = b.CreateStructGEP(Classes.at("Object").type, function->getArg(0), 1, "count.ptr");
        b.CreateAtomicRMW(llvm::AtomicRMWInst::Add, count, b.getInt64(1), llvm::MaybeAlign(8), llvm::AtomicOrdering::Monotonic);
        b.CreateBr(doneBlock);

        b.SetInsertPoint(doneBlock);
        b.CreateRetVoid();
    });
}

// void bp.release(ptr object): one reference less to the object, if there is
// one. The last one destroys it: its drop function releases its fields
// (see codegenDropFunction), then its memory is freed, unless the cycle
// collector's roots buffer holds it: the collector frees it then. Any other
// release may have cut the last outside reference to a cycle, so it tells the
// cycle collector.
llvm::Function* CodeGenerator::getReleaseFunction() {
    auto* type = llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false);
    return getOrCreateRuntimeFunction("bp.release", type, [&](llvm::Function* function, llvm::IRBuilder<>& b) {
        llvm::Value* object = function->getArg(0);
        llvm::BasicBlock* countBlock = llvm::BasicBlock::Create(TheContext, "count", function);
        llvm::BasicBlock* destroyBlock = llvm::BasicBlock::Create(TheContext, "destroy", function);
        llvm::BasicBlock* rootBlock = llvm::BasicBlock::Create(TheContext, "possible.root", function);
        llvm::BasicBlock* doneBlock = llvm::BasicBlock::Create(TheContext, "done", function);
        b.CreateCondBr(b.CreateIsNull(object), doneBlock, countBlock);

        b.SetInsertPoint(countBlock);
        llvm::StructType* header = Classes.at("Object").type;
        llvm::Value* count = b.CreateStructGEP(header, object, 1, "count.ptr");
        llvm::Value* before = b.CreateAtomicRMW(llvm::AtomicRMWInst::Sub, count, b.getInt64(1), llvm::MaybeAlign(8),
                                                llvm::AtomicOrdering::AcquireRelease);
        b.CreateCondBr(b.CreateICmpEQ(before, b.getInt64(1)), destroyBlock, rootBlock);

        b.SetInsertPoint(rootBlock);
        b.CreateCall(getPossibleRootFunction(), {object});
        b.CreateBr(doneBlock);

        // While the drop function runs, the destructors may retain and
        // release the object: the count stays 1, so that never destroys it
        // again. If it is more than 1 when they are done, one of them kept
        // a reference to the object, which would outlive it.
        b.SetInsertPoint(destroyBlock);
        b.CreateStore(b.getInt64(1), count);
        llvm::Value* cycle = b.CreateStructGEP(header, object, 2, "cycle.ptr");
        b.CreateStore(b.CreateAnd(b.CreateLoad(b.getInt64Ty(), cycle), b.getInt64(~3ULL)), cycle); // black: see CycleCollector.cpp
        llvm::Value* vtable = b.CreateLoad(b.getPtrTy(), b.CreateStructGEP(header, object, 0, "vtable.ptr"), "vtable");
        llvm::Value* drop = b.CreateLoad(b.getPtrTy(), b.CreateConstInBoundsGEP1_32(b.getPtrTy(), vtable, DropSlot), "drop");
        b.CreateCall(llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy()}, false), drop, {object});
        llvm::BasicBlock* keptBlock = llvm::BasicBlock::Create(TheContext, "kept", function);
        llvm::BasicBlock* freeBlock = llvm::BasicBlock::Create(TheContext, "free", function);
        llvm::Value* after = b.CreateLoad(b.getInt64Ty(), count, "count.after");
        b.CreateCondBr(b.CreateICmpNE(after, b.getInt64(1)), keptBlock, freeBlock);

        b.SetInsertPoint(keptBlock);
        b.CreateCall(getOrCreatePanicFunction(),
                     {b.CreateGlobalString("A destructor kept a reference to its object, which outlives it", "kept.message")});
        b.CreateUnreachable();

        b.SetInsertPoint(freeBlock);
        b.CreateStore(b.getInt64(0), count);
        llvm::BasicBlock* releaseMemoryBlock = llvm::BasicBlock::Create(TheContext, "free.memory", function);
        llvm::Value* buffered = b.CreateAnd(b.CreateLoad(b.getInt64Ty(), cycle), b.getInt64(4));
        b.CreateCondBr(b.CreateICmpNE(buffered, b.getInt64(0)), doneBlock, releaseMemoryBlock);
        b.SetInsertPoint(releaseMemoryBlock);
        b.CreateCall(getFreeFunction(), {object});
        b.CreateBr(doneBlock);

        b.SetInsertPoint(doneBlock);
        b.CreateRetVoid();
    });
}

llvm::FunctionCallee CodeGenerator::getFreeFunction() {
    return TheModule->getOrInsertFunction("free", llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false));
}

void CodeGenerator::emitRetain(llvm::Value* object) {
    Builder.CreateCall(getRetainFunction(), {object});
}

void CodeGenerator::emitRelease(llvm::Value* object) {
    Builder.CreateCall(getReleaseFunction(), {object});
}

// Stores `object`, a reference of its own (see codegenObjectValue), into a
// variable or field, and releases the object the place held before, if any.
void CodeGenerator::storeObject(llvm::Value* place, llvm::Value* object) {
    llvm::Value* previous = Builder.CreateLoad(Builder.getPtrTy(), place, "previous");
    Builder.CreateStore(object, place);
    emitRelease(previous);
}

// A local variable for an object, in the current scope: it is null until it
// is assigned and after its scope ends, so a path that skips its declaration
// (a switch section) never releases an object it doesn't hold.
llvm::AllocaInst* CodeGenerator::createObjectVariable(const std::string& name) {
    llvm::AllocaInst* variable = createEntryBlockAlloca(CurrentFunction, Builder.getPtrTy(), name);
    llvm::IRBuilder<> entry(variable->getParent(), std::next(variable->getIterator()));
    entry.CreateStore(llvm::ConstantPointerNull::get(Builder.getPtrTy()), variable);
    ObjectScopes.back().push_back(variable);
    return variable;
}

// Releases the objects of a scope's variables, latest first, and clears them.
void CodeGenerator::releaseObjectScope(const std::vector<llvm::AllocaInst*>& scope) {
    for (auto variable = scope.rbegin(); variable != scope.rend(); ++variable) {
        emitRelease(Builder.CreateLoad(Builder.getPtrTy(), *variable, (*variable)->getName() + ".val"));
        Builder.CreateStore(llvm::ConstantPointerNull::get(Builder.getPtrTy()), *variable);
    }
}

// Before a jump out of scopes: releases the objects of every scope deeper
// than `depth`, innermost first; 0 for a return.
void CodeGenerator::releaseObjectScopes(size_t depth) {
    for (size_t scope = ObjectScopes.size(); scope > depth; --scope) {
        releaseObjectScope(ObjectScopes[scope - 1]);
    }
}

// Generates `expr` as the object a member is used through, or an operand of
// `==`. A local variable and `this` are only borrowed: nothing can change
// them while the member is used. Anything else is a reference of its own,
// with `owned`, which the caller releases after using it.
llvm::Value* CodeGenerator::codegenObjectOperand(ExprAST& expr, const ClassInfo& expected, bool& owned) {
    owned = false;
    if (auto* placeholder = dynamic_cast<PlaceholderExprAST*>(&expr); placeholder && BoundPlaceholders.count(placeholder)) {
        const BoundValue& bound = BoundPlaceholders.at(placeholder);
        if (!bound.type.objectClass || !checkConvertible(*bound.type.objectClass, expected)) {
            return nullptr;
        }
        return bound.value; // the `?.` holds it
    }
    const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&expr);
    const bool borrowed = (dynamic_cast<ThisExprAST*>(&expr) && CurrentThis)
        || (identifier && getNamedValue(identifier->getName()) && findObjectVariable(identifier->getName()));
    if (borrowed) {
        const ClassInfo* actual = objectClassOf(expr);
        if (!actual || !checkConvertible(*actual, expected)) {
            return nullptr;
        }
        return identifier ? loadVariable(identifier->getName(), true) : CurrentThis;
    }
    owned = true;
    return codegenObjectValue(expr, expected);
}

// `Name.<drop>(this)`, which the last release of an object of the class runs:
// first the destructors, the class's own before its superclass's, then
// releases the objects in the object's fields in reverse declaration order.
// The fields of a superclass come first in an object, so the class's own
// fields go before those it inherits. Every destructor can still use every
// field, even through a method that a subclass overrides.
//
// The destructors run only if the object is still Alive, and the fields are
// null once released, so dropping an object again releases nothing twice.
bool CodeGenerator::codegenDropFunction(const ClassInfo& info) {
    if (info.destroy && !codegenDestroyFunction(info)) {
        return false;
    }

    llvm::Function* function = info.drop;
    function->getArg(0)->setName("this");
    Builder.SetInsertPoint(llvm::BasicBlock::Create(TheContext, "entry", function));
    const ClassInfo* destroying = &info;
    while (destroying && !destroying->destroy) {
        destroying = destroying->superclass;
    }
    if (destroying) {
        Builder.CreateCall(destroying->destroy, {function->getArg(0)});
    }
    for (const auto& [name, field] : objectFieldsInReleaseOrder(info)) {
        llvm::Value* pointer = instanceFieldPointer(function->getArg(0), field->owner->name + "." + name, *field);
        llvm::Value* value = Builder.CreateLoad(Builder.getPtrTy(), pointer, name + ".val");
        Builder.CreateStore(llvm::ConstantPointerNull::get(Builder.getPtrTy()), pointer);
        emitRelease(value);
    }
    Builder.CreateRetVoid();
    return !llvm::verifyFunction(*function, &llvm::errs());
}

// The instance fields of an object of class `info` that hold objects, last
// declared first: a class's own fields before those it inherits, which come
// first in the object.
std::vector<std::pair<std::string, const CodeGenerator::ClassInfo::Field*>>
CodeGenerator::objectFieldsInReleaseOrder(const ClassInfo& info) {
    std::vector<std::pair<std::string, const ClassInfo::Field*>> objectFields;
    for (const ClassInfo* owner = &info; owner; owner = owner->superclass) {
        for (const auto& [name, field] : owner->fields) {
            if (field.objectClass && !field.isStatic()) {
                objectFields.emplace_back(name, &field);
            }
        }
    }
    std::sort(objectFields.begin(), objectFields.end(),
              [](const auto& a, const auto& b) { return a.second->index > b.second->index; });
    return objectFields;
}

// `Name.<destroy>(this)`, for a class with its own destructor: if the object
// is still Alive, makes it Destroying and runs its destructors, the class's
// own first. Whoever calls it decides whether the object becomes Destroyed.
bool CodeGenerator::codegenDestroyFunction(const ClassInfo& info) {
    llvm::Function* function = info.destroy;
    llvm::Value* object = function->getArg(0);
    object->setName("this");
    Builder.SetInsertPoint(llvm::BasicBlock::Create(TheContext, "entry", function));
    llvm::BasicBlock* runBlock = llvm::BasicBlock::Create(TheContext, "destructors", function);
    llvm::BasicBlock* doneBlock = llvm::BasicBlock::Create(TheContext, "done", function);
    llvm::Value* state = destructionStatePointer(info, object);
    Builder.CreateCondBr(Builder.CreateICmpEQ(Builder.CreateLoad(Builder.getInt8Ty(), state, "state"), Builder.getInt8(Alive)),
                         runBlock, doneBlock);
    Builder.SetInsertPoint(runBlock);
    Builder.CreateStore(Builder.getInt8(Destroying), state);
    emitDestructorChain(info, object);
    Builder.CreateBr(doneBlock);
    Builder.SetInsertPoint(doneBlock);
    Builder.CreateRetVoid();
    return !llvm::verifyFunction(*function, &llvm::errs());
}

// Calls the destructors of `info` and its superclasses on `object`, the
// class's own first.
void CodeGenerator::emitDestructorChain(const ClassInfo& info, llvm::Value* object) {
    for (const ClassInfo* owner = &info; owner; owner = owner->superclass) {
        if (owner->destructor) {
            Builder.CreateCall(owner->destructor, {object});
        }
    }
}

// `object.~Name()`: runs the destructors of the object's class (which may be
// a subclass of Name) early, while other references to it may remain. The
// object is Destroying while they run, and Destroyed after; its fields stay
// until its last reference goes, which then skips the destructors. Calling
// the destructor of an object that is not Alive aborts.
llvm::Value* CodeGenerator::codegenDestructorCall(CallExprAST& node, bool valueUsed) {
    const std::string className = node.getName().substr(1);
    if (valueUsed) {
        return logError(("The destructor call '" + node.getName() + "()' returns nothing, so it has no value").c_str());
    }
    const ClassInfo* owner = nullptr;
    llvm::Value* object = nullptr;
    bool owned = false;
    if (dynamic_cast<SuperExprAST*>(node.getReceiver())) {
        return logError("A destructor is called on an object, not on 'super'");
    }
    if (!codegenMemberOwner(*node.getReceiver(), owner, object, owned)) {
        return nullptr;
    }
    if (!object) {
        return logError(("The destructor of class '" + owner->name + "' is called on an object, not on the class").c_str());
    }
    if (owner->name != className) {
        return logError(("An object of class '" + owner->name + "' is destroyed with '~" + owner->name + "()', not '"
                         + node.getName() + "()'").c_str());
    }
    const ClassInfo* declaring = owner;
    while (declaring && !declaring->destructorDeclaration) {
        declaring = declaring->superclass;
    }
    if (!declaring) {
        return logError(("Class '" + owner->name + "' has no destructor, nor does any of its superclasses").c_str());
    }
    if (!checkAccess(*declaring, declaring->destructorDeclaration->getAccess(), "The destructor of class '" + declaring->name + "'")) {
        return nullptr;
    }

    llvm::Value* state = destructionStatePointer(*owner, object);
    emitRuntimeCheck(Builder.CreateICmpNE(Builder.CreateLoad(Builder.getInt8Ty(), state, "state"), Builder.getInt8(Alive)),
                     "Destructor '" + node.getName() + "()' called on an object that was already destroyed");
    llvm::Value* entry = Builder.CreateConstInBoundsGEP1_32(Builder.getPtrTy(), loadVtable(object), DestroySlot);
    Builder.CreateCall(llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false),
                       Builder.CreateLoad(Builder.getPtrTy(), entry, "destroy"), {object});
    Builder.CreateStore(Builder.getInt8(Destroyed), state);
    if (owned) {
        emitRelease(object);
    }
    return llvm::ConstantInt::getTrue(TheContext);
}

// The vtable of the class of `object`, from its header.
llvm::Value* CodeGenerator::loadVtable(llvm::Value* object) {
    return Builder.CreateLoad(Builder.getPtrTy(), Builder.CreateStructGEP(Classes.at("Object").type, object, 0, "vtable.ptr"),
                              "vtable");
}

// `this` outside the places an object can go so far.
llvm::Value* CodeGenerator::visit(ThisExprAST&) {
    if (!CurrentThis) {
        return logError(InSuperArguments ? "The arguments of super(...) can't use 'this': the object isn't set up yet"
                                         : "'this' only exists in instance methods, constructors and instance field initializers");
    }
    return reportObjectValue("'this'", *CurrentClass);
}

// `super` other than as the receiver of a call, which the parser prevents.
llvm::Value* CodeGenerator::visit(SuperExprAST&) {
    return logError("'super' can only call a method of the superclass: super.method(...)");
}

// `super(args);` anywhere but at the start of a constructor, where
// codegenMethodBody generates it.
llvm::Value* CodeGenerator::visit(SuperCallStmtAST&) {
    return logError("super(...) can only be the first statement of a constructor");
}

// Generates `expr` for a place that holds an object of class `expected`: a
// variable, field, parameter or return value of that class, or the object a
// member is used through. See checkConvertible. Objects are only
// generated here, so the code for primitive values never sees one.
//
// The result is a reference of its own: `new` and calls make one, and the
// object of a variable, field or `this` is retained. Whoever uses it stores
// it (see storeObject), passes it on, or releases it.
llvm::Value* CodeGenerator::codegenObjectValue(ExprAST& expr, const ClassInfo& expected) {
    if (auto* newExpr = dynamic_cast<NewExprAST*>(&expr)) {
        auto created = Classes.find(newExpr->getClassName());
        if (created != Classes.end() && !checkConvertible(created->second, expected)) {
            return nullptr;
        }
        return codegenNew(*newExpr);
    }
    if (dynamic_cast<ThisExprAST*>(&expr) && !CurrentThis) {
        return visit(static_cast<ThisExprAST&>(expr)); // reports where 'this' doesn't exist
    }
    if (isNullLiteral(&expr)) {
        return logError(("null isn't an object of class '" + expected.name + "': only the nullable type " + expected.name
                         + "? holds null").c_str());
    }

    const ClassInfo* actual = objectClassOf(expr);
    if (!actual) {
        return logError(("Expected an object of class '" + expected.name + "'").c_str());
    }
    if (!checkConvertible(*actual, expected)) {
        return nullptr;
    }

    if (dynamic_cast<ThisExprAST*>(&expr)) {
        emitRetain(CurrentThis);
        return CurrentThis;
    }
    if (auto* placeholder = dynamic_cast<PlaceholderExprAST*>(&expr)) {
        llvm::Value* object = BoundPlaceholders.at(placeholder).value;
        emitRetain(object);
        return object;
    }
    if (dynamic_cast<SafeNavExprAST*>(&expr)) {
        return logError(mayBeNull("The result of '?.'").c_str());
    }
    if (auto* cast = dynamic_cast<CastExprAST*>(&expr)) {
        return codegenClassCast(*cast);
    }
    if (auto* test = dynamic_cast<TypeTestExprAST*>(&expr)) {
        return visit(*test); // `as`, whose result may be null
    }
    if (auto* coalesce = dynamic_cast<CoalesceExprAST*>(&expr)) {
        if (nullableTypeOfExpr(expr)) {
            return logError(mayBeNull("The result of '??', whose right operand may be null,").c_str());
        }
        return codegenCoalesce(*coalesce, nullptr);
    }
    if (const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&expr)) {
        llvm::Value* object = loadVariable(identifier->getName(), true);
        if (object) {
            emitRetain(object);
        }
        return object;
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
        llvm::Value* value = field ? loadField(*owner, object, member->getMember(), *field, true) : nullptr;
        if (value) {
            emitRetain(value); // before the owner goes, which may release the field
        }
        if (owned) {
            emitRelease(object);
        }
        return value;
    }
    return codegenCall(static_cast<CallExprAST&>(expr), true, true); // objectClassOf knows no other expressions
}

// `a == b` and `a != b` on objects: whether they are the same object. Each
// class must be the other's or a subclass of it, or the result would always
// be false.
llvm::Value* CodeGenerator::codegenObjectEquality(BinaryExprAST& node, const ClassInfo* leftClass, const ClassInfo* rightClass) {
    if (!leftClass || !rightClass) {
        const ClassInfo& objectClass = leftClass ? *leftClass : *rightClass;
        return logError(("Cannot compare an object of class '" + objectClass.name
                         + "' with a value that isn't an object").c_str());
    }
    if (!isSubclassOf(leftClass, *rightClass) && !isSubclassOf(rightClass, *leftClass)) {
        return logError(("Cannot compare objects of classes '" + leftClass->name + "' and '" + rightClass->name
                         + "': neither is a subclass of the other, so they are never the same object").c_str());
    }
    bool leftOwned = false;
    bool rightOwned = false;
    llvm::Value* left = codegenObjectOperand(*node.getLHS(), *leftClass, leftOwned);
    llvm::Value* right = left ? codegenObjectOperand(*node.getRHS(), *rightClass, rightOwned) : nullptr;
    if (!right) {
        return nullptr;
    }
    llvm::Value* result = node.getOp() == BinaryExprAST::EQUAL ? Builder.CreateICmpEQ(left, right, "same")
                                                                 : Builder.CreateICmpNE(left, right, "different");
    setValuePrimitiveKind(result, PrimitiveTypeAST::BOOL);
    for (auto [operand, owned] : {std::pair{left, leftOwned}, std::pair{right, rightOwned}}) {
        if (owned) {
            emitRelease(operand);
        }
    }
    return result;
}

// Whether an object of class `actual` can go where one of class `expected`
// is needed: the same class or a superclass. Reports an error if not.
bool CodeGenerator::checkConvertible(const ClassInfo& actual, const ClassInfo& expected) {
    if (isSubclassOf(&actual, expected)) {
        return true;
    }
    logError(("Cannot convert " + actual.name + " to " + expected.name).c_str());
    return false;
}

// The class of the object `expr` evaluates to, or null if it isn't an object
// (or names something unknown, which generating it reports). Generates no
// code.
const CodeGenerator::ClassInfo* CodeGenerator::objectClassOf(ExprAST& expr) {
    if (dynamic_cast<ThisExprAST*>(&expr)) {
        return CurrentClass;
    }
    if (auto* placeholder = dynamic_cast<PlaceholderExprAST*>(&expr)) {
        auto bound = BoundPlaceholders.find(placeholder);
        return bound == BoundPlaceholders.end() ? nullptr : bound->second.type.objectClass;
    }
    if (auto* cast = dynamic_cast<CastExprAST*>(&expr)) {
        const auto* classType = dynamic_cast<const ClassTypeAST*>(cast->getType());
        return classType ? classOfType(classType) : nullptr;
    }
    if (auto* test = dynamic_cast<TypeTestExprAST*>(&expr); test && test->getKind() == TypeTestExprAST::AS) {
        auto target = Classes.find(test->getClassName());
        return target == Classes.end() ? nullptr : &target->second;
    }
    if (dynamic_cast<SafeNavExprAST*>(&expr)) {
        std::optional<ValueType> type = nullableTypeOfExpr(expr);
        return type ? type->objectClass : nullptr;
    }
    if (auto* coalesce = dynamic_cast<CoalesceExprAST*>(&expr)) {
        std::optional<ValueType> type = nullableTypeOfExpr(*coalesce->getLHS());
        return type ? type->objectClass : nullptr;
    }
    if (auto* newExpr = dynamic_cast<NewExprAST*>(&expr)) {
        auto objectClass = Classes.find(newExpr->getClassName());
        return objectClass == Classes.end() ? nullptr : &objectClass->second;
    }
    if (const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&expr)) {
        if (getNamedValue(identifier->getName())) {
            return findObjectVariable(identifier->getName());
        }
        const ClassInfo::Field* field = findField(identifier->getName());
        return field ? field->objectClass : nullptr;
    }

    const ClassInfo* owner = CurrentClass;
    bool isClassName = false;
    if (auto* member = dynamic_cast<MemberExprAST*>(&expr)) {
        if (!memberOwnerOf(*member->getOperand(), owner, isClassName)) {
            return nullptr;
        }
        const ClassInfo::Field* field = lookupField(*owner, member->getMember());
        return field ? field->objectClass : nullptr;
    }
    if (auto* call = dynamic_cast<CallExprAST*>(&expr)) {
        if (call->getReceiver() && !memberOwnerOf(*call->getReceiver(), owner, isClassName)) {
            return nullptr;
        }
        if (!owner) {
            return nullptr;
        }
        // Overloads with as many parameters as there are arguments return the
        // same class (see declareClassMembers), so any of them tells.
        const ClassInfo::Method* method = sizedMethod(*call, *owner);
        return method ? valueTypeOf(method->ast->getReturnType()).objectClass : nullptr;
    }
    return nullptr;
}

// For `operand.member`: the class whose member it is, and whether `operand`
// names that class (for a static member) rather than evaluating to an object
// of it. A variable or field hides a class of the same name. Generates no
// code; false if `operand` is neither.
bool CodeGenerator::memberOwnerOf(ExprAST& operand, const ClassInfo*& owner, bool& isClassName) {
    if (dynamic_cast<SuperExprAST*>(&operand)) {
        owner = CurrentClass ? CurrentClass->superclass : nullptr;
        isClassName = false;
        return owner != nullptr;
    }
    if (const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&operand)) {
        if (!getNamedValue(identifier->getName()) && !findField(identifier->getName())) {
            auto named = Classes.find(identifier->getName());
            if (named == Classes.end()) {
                return false;
            }
            owner = &named->second;
            isClassName = true;
            return true;
        }
    }
    owner = objectClassOf(operand);
    isClassName = false;
    return owner != nullptr;
}

// For `operand.member`: the class whose member it is, and the object it is
// used through, generated here; null when `operand` names the class. With
// `owned`, the object is a reference of its own, which the caller releases
// after using the member (see codegenObjectOperand). Reports an error if
// `operand` is neither an object nor a class.
bool CodeGenerator::codegenMemberOwner(ExprAST& operand, const ClassInfo*& owner, llvm::Value*& object, bool& owned) {
    owned = false;
    if (dynamic_cast<SuperExprAST*>(&operand)) {
        if (!CurrentThis) {
            logError(InSuperArguments ? "The arguments of super(...) can't use 'super': the object isn't set up yet"
                                      : "'super' only exists in instance methods, constructors and instance field initializers");
            return false;
        }
        owner = CurrentClass->superclass;
        object = CurrentThis;
        return true;
    }
    bool isClassName = false;
    if (!memberOwnerOf(operand, owner, isClassName)) {
        if (const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&operand)) {
            const std::string& name = identifier->getName();
            logError((getNamedValue(name) || findField(name) ? "'" + name + "' is not an object, so it has no members"
                                                             : "Unknown variable or class '" + name + "'").c_str());
        } else if (dynamic_cast<NewExprAST*>(&operand)) {
            codegenNew(static_cast<NewExprAST&>(operand)); // reports the unknown class
        } else {
            logError("Only objects and classes have members");
        }
        return false;
    }
    object = nullptr;
    if (!isClassName) {
        object = codegenObjectOperand(operand, *owner, owned);
        return object != nullptr;
    }
    return true;
}

// What a declared type of a value means: see ValueType. Not for arrays.
CodeGenerator::ValueType CodeGenerator::valueTypeOf(const TypeAST* type) const {
    if (const auto* nullableType = dynamic_cast<const NullableTypeAST*>(type)) {
        ValueType valueType = valueTypeOf(nullableType->getInner());
        valueType.nullable = true;
        return valueType;
    }
    ValueType valueType;
    if ((valueType.objectClass = classOfType(type))) {
        return valueType;
    }
    if (const PrimitiveTypeAST* primitiveType = getPrimitiveType(type)) {
        valueType.kind = primitiveType->getKind();
    }
    return valueType;
}

// The class a type names, or null for any other type.
const CodeGenerator::ClassInfo* CodeGenerator::classOfType(const TypeAST* type) const {
    const auto* classType = dynamic_cast<const ClassTypeAST*>(type);
    if (!classType) {
        return nullptr;
    }
    auto objectClass = Classes.find(classType->getName());
    return objectClass == Classes.end() ? nullptr : &objectClass->second;
}

// Reports an error if `type` names a class that doesn't exist. `where` says
// where the type is written.
bool CodeGenerator::checkTypeExists(const TypeAST* type, const std::string& where) {
    if (const auto* nullableType = dynamic_cast<const NullableTypeAST*>(type)) {
        type = nullableType->getInner();
    }
    const auto* classType = dynamic_cast<const ClassTypeAST*>(type);
    if (classType && !Classes.count(classType->getName())) {
        logError(("Unknown type '" + classType->getName() + "' in " + where).c_str());
        return false;
    }
    return true;
}

// Array visitor implementations

llvm::Value* CodeGenerator::visit(ArrayLiteralExprAST& node) {
    return logError("Array literal can only be used as a direct initializer in a variable declaration");
}

llvm::Value* CodeGenerator::visit(ArrayNewExprAST& node) {
    return logError("new[] expression can only be used as a direct initializer in a variable declaration");
}

// `ClassName.field` reads a static field, and `object.field` a field of an
// object. Otherwise the member is `length`: `xs.length` is the array's
// element count, `s.length` the str's character count, both as u32.
llvm::Value* CodeGenerator::visit(MemberExprAST& node) {
    const ClassInfo* owner = nullptr;
    bool isClassName = false;
    if (memberOwnerOf(*node.getOperand(), owner, isClassName)) {
        llvm::Value* object = nullptr;
        bool owned = false;
        if (!isClassName && !(object = codegenObjectOperand(*node.getOperand(), *owner, owned))) {
            return nullptr;
        }
        const ClassInfo::Field* field = isClassName ? findStaticField(owner->name, node.getMember())
                                                    : findInstanceField(*owner, node.getMember());
        llvm::Value* value = field ? loadField(*owner, object, node.getMember(), *field) : nullptr;
        if (owned) {
            emitRelease(object);
        }
        return value;
    }

    const auto* identifier = dynamic_cast<const IdentifierExprAST*>(node.getOperand());
    if (identifier && !getNamedValue(identifier->getName()) && !findField(identifier->getName())) {
        return logError(("Unknown variable or class '" + identifier->getName() + "'").c_str());
    }
    if (node.getMember() != "length") {
        return logError(("Unknown member '" + node.getMember()
                         + "': only objects and classes have fields, and str and arrays have 'length'").c_str());
    }

    if (identifier) {
        if (NamedRuntimeArrayElementKinds.count(identifier->getName())) {
            llvm::AllocaInst* array = getNamedValue(identifier->getName());
            llvm::Value* lengthPointer = Builder.CreateStructGEP(getRuntimeArrayType(), array, 0);
            llvm::Value* length = Builder.CreateTrunc(Builder.CreateLoad(Builder.getInt64Ty(), lengthPointer),
                                                      Builder.getInt32Ty(), "array.length");
            setValuePrimitiveKind(length, PrimitiveTypeAST::UINT32);
            return length;
        }
        auto arrayType = NamedArrayTypes.find(identifier->getName());
        if (arrayType != NamedArrayTypes.end()) {
            llvm::Value* length = Builder.getInt32(static_cast<uint32_t>(arrayType->second->getNumElements()));
            setValuePrimitiveKind(length, PrimitiveTypeAST::UINT32);
            return length;
        }
    }
    llvm::Value* value = node.getOperand()->codegen(*this);
    if (!value) {
        return nullptr;
    }
    if (inferPrimitiveKind(value) != PrimitiveTypeAST::STR) {
        return logError("'length' needs a str or an array");
    }
    llvm::Value* length = Builder.CreateTrunc(strLength(Builder, value), Builder.getInt32Ty(), "str.length");
    setValuePrimitiveKind(length, PrimitiveTypeAST::UINT32);
    return length;
}

// {i64 length, ptr elements}: an array whose length is only known at runtime.
llvm::StructType* CodeGenerator::getRuntimeArrayType() {
    return llvm::StructType::get(TheContext, {Builder.getInt64Ty(), llvm::PointerType::getUnqual(TheContext)});
}

// The address of `name[index]` in a runtime-length array; an index past the
// end (or negative) aborts.
llvm::Value* CodeGenerator::runtimeArrayElementPointer(const std::string& name, ExprAST& indexExpr) {
    llvm::AllocaInst* array = getNamedValue(name);
    llvm::Value* index = indexExpr.codegen(*this);
    if (!index) return nullptr;
    if (!isIntegerPrimitiveKind(inferPrimitiveKind(index))) return logError("An array index must be an integer");
    index = castValueToType(index, Builder.getInt64Ty()); // a negative index becomes too large

    llvm::Value* length = Builder.CreateLoad(Builder.getInt64Ty(), Builder.CreateStructGEP(getRuntimeArrayType(), array, 0), name + ".length");
    emitRuntimeCheck(Builder.CreateICmpUGE(index, length), "Array index out of bounds");
    llvm::Value* elements = Builder.CreateLoad(Builder.getPtrTy(), Builder.CreateStructGEP(getRuntimeArrayType(), array, 1), name + ".elements");
    llvm::Type* elementType = getLLVMType(NamedRuntimeArrayElementKinds.at(name));
    return Builder.CreateGEP(elementType, elements, index, name + ".elem.ptr");
}

llvm::Value* CodeGenerator::visit(IndexExprAST& node) {
    auto runtimeArray = NamedRuntimeArrayElementKinds.find(node.getName());
    if (runtimeArray != NamedRuntimeArrayElementKinds.end()) {
        llvm::Value* pointer = runtimeArrayElementPointer(node.getName(), *node.getIndex());
        if (!pointer) return nullptr;
        llvm::Value* element = Builder.CreateLoad(getLLVMType(runtimeArray->second), pointer, node.getName() + ".elem");
        setValuePrimitiveKind(element, runtimeArray->second);
        return element;
    }

    auto it = NamedArrayTypes.find(node.getName());
    if (it == NamedArrayTypes.end()) {
        // Not an array, so a str variable or field: s[i] counts characters,
        // not bytes; past the end aborts.
        llvm::Value* str = loadVariable(node.getName());
        if (!str) return nullptr;
        PrimitiveTypeAST::PrimitiveKind strKind;
        if (!getValuePrimitiveKind(str, strKind) || strKind != PrimitiveTypeAST::STR) {
            return logError(("Variable '" + node.getName() + "' is not an array or a str").c_str());
        }
        llvm::Value* index = node.getIndex()->codegen(*this);
        if (!index) return nullptr;
        if (!isIntegerPrimitiveKind(inferPrimitiveKind(index))) return logError("A str index must be an integer");
        index = castValueToType(index, Builder.getInt64Ty()); // a negative index becomes too large
        llvm::Value* character = Builder.CreateCall(getStrCharAtFunction(), {str, index}, "str.char");
        setValuePrimitiveKind(character, PrimitiveTypeAST::CHAR);
        return character;
    }
    llvm::AllocaInst* arrAlloca = getNamedValue(node.getName());
    if (!arrAlloca) return logError("Unknown array variable in index expression");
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
    auto runtimeArray = NamedRuntimeArrayElementKinds.find(node.getName());
    if (runtimeArray != NamedRuntimeArrayElementKinds.end()) {
        llvm::Value* pointer = runtimeArrayElementPointer(node.getName(), *node.getIndex());
        if (!pointer) return nullptr;
        llvm::Value* value = codegenWithExpectedType(*node.getValue(), runtimeArray->second);
        if (!value) return nullptr;
        value = convertImplicitly(value, runtimeArray->second);
        if (!value) return nullptr;
        Builder.CreateStore(value, pointer);
        return value;
    }

    llvm::AllocaInst* arrAlloca = getNamedValue(node.getName());
    if (!arrAlloca) {
        if (const ClassInfo::Field* field = findField(node.getName())) {
            return logError(field->kind == PrimitiveTypeAST::STR
                ? "A str is immutable: its characters can't be assigned"
                : "Variable is not an array");
        }
        return logError("Unknown array variable in index assignment");
    }
    PrimitiveTypeAST::PrimitiveKind namedKind;
    if (getNamedPrimitiveKind(node.getName(), namedKind) && namedKind == PrimitiveTypeAST::STR) {
        return logError("A str is immutable: its characters can't be assigned");
    }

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

// The value a field has before its initializer runs, and that a field
// without one keeps. A str gets "", although a str field must be initialized
// or assigned by the constructor: a method called before that can still read it.
llvm::Constant* CodeGenerator::getZeroValue(PrimitiveTypeAST::PrimitiveKind kind) {
    if (kind == PrimitiveTypeAST::STR) {
        return llvm::cast<llvm::Constant>(createStrLiteral(""));
    }
    if (isFractionalPrimitiveKind(kind)) {
        llvm::Type* componentType = getFractionalComponentType(kind);
        return llvm::ConstantStruct::get(getFractionalLLVMType(kind), {
            llvm::ConstantInt::get(componentType, 0), llvm::ConstantInt::get(componentType, 1)}); // 0/1
    }
    return llvm::Constant::getNullValue(getLLVMType(kind));
}

// Lays out the fields of a class and declares its methods and static
// initializer, so that method bodies and field initializers can refer to any
// member of any class. Static fields are globals that start at their zero
// value.
// Reads the ':' list of a class: a superclass, which must come first (Object
// without one), and the blueprint Application, the only blueprint so far.
// A class can't inherit from itself, directly or through other classes.
bool CodeGenerator::resolveSupertypes(ClassAST& node, ClassInfo& info) {
    info.isAbstract = node.getIsAbstract();
    info.isFinal = node.getIsFinal();
    info.superclass = &Classes.at("Object");
    const std::vector<std::string>& names = node.getSupertypeNames();
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i] == "Application") {
            info.isApplication = true;
            continue;
        }
        auto superclass = Classes.find(names[i]);
        if (superclass == Classes.end()) {
            logError(("Unknown class or blueprint '" + names[i] + "' in the ':' list of class '" + info.name + "'").c_str());
            return false;
        }
        if (info.superclass != &Classes.at("Object")) {
            logError(("Class '" + info.name + "' lists two classes, '" + info.superclass->name + "' and '" + names[i]
                      + "': a class has at most one superclass").c_str());
            return false;
        }
        if (superclass->second.isFinal) {
            logError(("Class '" + info.name + "' can't extend class '" + names[i] + "', which is final").c_str());
            return false;
        }
        if (i != 0) {
            logError(("Class '" + names[i] + "' must come first in the ':' list of class '" + info.name
                      + "': a class has at most one superclass, which comes first").c_str());
            return false;
        }
        info.superclass = &superclass->second;
    }

    for (const ClassInfo* ancestor = info.superclass; ancestor; ancestor = ancestor->superclass) {
        if (ancestor == &info) {
            logError(("Class '" + info.name + "' inherits from itself").c_str());
            return false;
        }
    }
    return true;
}

// `Name.<vtable>`, from the vtable functions of a declared class.
void CodeGenerator::createVtable(ClassInfo& info) {
    auto* type = llvm::ArrayType::get(Builder.getPtrTy(), info.vtableFunctions.size());
    info.vtable = new llvm::GlobalVariable(*TheModule, type, true, llvm::GlobalValue::InternalLinkage,
                                           llvm::ConstantArray::get(type, info.vtableFunctions), info.name + ".<vtable>");
}

// Whether two types are the same type.
bool CodeGenerator::sameType(const TypeAST* a, const TypeAST* b) {
    if (const auto* primitive = dynamic_cast<const PrimitiveTypeAST*>(a)) {
        const auto* other = dynamic_cast<const PrimitiveTypeAST*>(b);
        return other && other->getKind() == primitive->getKind();
    }
    if (const auto* classType = dynamic_cast<const ClassTypeAST*>(a)) {
        const auto* other = dynamic_cast<const ClassTypeAST*>(b);
        return other && other->getName() == classType->getName();
    }
    if (const auto* arrayType = dynamic_cast<const ArrayTypeAST*>(a)) {
        const auto* other = dynamic_cast<const ArrayTypeAST*>(b);
        return other && sameType(arrayType->getElementType(), other->getElementType());
    }
    if (const auto* nullableType = dynamic_cast<const NullableTypeAST*>(a)) {
        const auto* other = dynamic_cast<const NullableTypeAST*>(b);
        return other && sameType(nullableType->getInner(), other->getInner());
    }
    return false;
}

// Whether `method`, declared in class `info`, can override the method it
// inherits with its name and parameter types; reports an error if not. Only
// instance methods that aren't private or final are overridden, by a method
// with the same return type that is at least as accessible.
bool CodeGenerator::checkOverride(const ClassInfo& info, const MethodImplAST& method, const ClassInfo::Method& inherited) {
    const std::string name = describeSignature(info.name + "." + method.getName(), inherited);
    const std::string inheritedName = describeSignature(inherited.owner->name + "." + method.getName(), inherited);
    const std::string start = "Method '" + name + "' has the parameter types of method '" + inheritedName + "', ";
    if (method.getIsStatic() || inherited.isStatic()) {
        logError((start + "but static methods can't be overridden or hidden").c_str());
        return false;
    }
    if (inherited.access() == Access::Private) {
        logError((start + "which is private, so it can't be overridden").c_str());
        return false;
    }
    if (inherited.ast->getIsFinal()) {
        logError((start + "which is final, so it can't be overridden").c_str());
        return false;
    }

    if (!sameType(method.getReturnType(), inherited.ast->getReturnType())) {
        logError(("Method '" + name + "' overrides '" + inheritedName + "', so it must have the same return type").c_str());
        return false;
    }
    if (method.getAccess() < inherited.access()) {
        logError(("Method '" + name + "' overrides " + (inherited.access() == Access::Public ? "public" : "protected")
                  + " method '" + inheritedName + "', so it must be at least as accessible").c_str());
        return false;
    }
    return true;
}

// Declares the members of a class after those of its superclasses, whose
// fields start its objects.
bool CodeGenerator::declareClassAndSuperclasses(ClassInfo& info) {
    if (info.type) {
        return true; // already declared, or Object
    }
    ClassInfo& superclass = Classes.at(info.superclass->name);
    return declareClassAndSuperclasses(superclass) && declareClassMembers(*ClassDeclarations.at(info.name), info);
}

bool CodeGenerator::declareClassMembers(ClassAST& node, ClassInfo& info) {
    // The superclass's fields come first, so its code finds them at the same
    // places in an object of this class.
    std::vector<llvm::Type*> fieldTypes = info.superclass->type->elements().vec();
    info.vtableFunctions = info.superclass->vtableFunctions; // overrides replace their entries
    info.vtableFunctions[NameSlot] = llvm::cast<llvm::Constant>(createStrLiteral(info.name));
    info.vtableFunctions[SuperSlot] = info.superclass->vtable;
    info.drop = llvm::Function::Create(llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false),
                                       llvm::Function::ExternalLinkage, info.name + ".<drop>", TheModule.get());
    info.vtableFunctions[DropSlot] = info.drop;
    info.children = llvm::Function::Create(llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false),
                                           llvm::Function::InternalLinkage, info.name + ".<children>", TheModule.get());
    info.vtableFunctions[ChildrenSlot] = info.children;
    info.stateIndex = info.superclass->stateIndex;
    if (node.getDestructor()) {
        auto* type = llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false);
        info.destructor = llvm::Function::Create(type, llvm::Function::ExternalLinkage, info.name + ".~" + info.name, TheModule.get());
        info.destructorDeclaration = node.getDestructor();
        info.destroy = llvm::Function::Create(type, llvm::Function::ExternalLinkage, info.name + ".<destroy>", TheModule.get());
        info.vtableFunctions[DestroySlot] = info.destroy;
        if (info.stateIndex < 0) {
            info.stateIndex = static_cast<int>(fieldTypes.size());
            fieldTypes.push_back(Builder.getInt8Ty());
        }
    }
    unsigned staticFieldCount = 0;
    for (const auto& field : node.getFields()) {
        if (!checkTypeExists(field->getType(), "field '" + info.name + "." + field->getName() + "'")) {
            return false;
        }
        // An object field starts as null: see loadField.
        const ValueType fieldType = valueTypeOf(field->getType());
        const ClassInfo* objectClass = fieldType.objectClass;
        const PrimitiveTypeAST::PrimitiveKind kind = fieldType.kind;
        llvm::Type* type = getLLVMType(field->getType());
        if (info.fields.count(field->getName())) {
            logError(("Field '" + field->getName() + "' is declared twice in class '" + info.name + "'").c_str());
            return false;
        }
        if (const ClassInfo::Field* inherited = lookupField(*info.superclass, field->getName())) {
            logError(("Class '" + info.name + "' declares field '" + field->getName() + "', but it already inherits field '"
                      + inherited->owner->name + "." + field->getName() + "'").c_str());
            return false;
        }
        // A nullable field starts as null.
        if (field->getIsStatic()) {
            llvm::Constant* zero = objectClass || fieldType.nullable ? llvm::Constant::getNullValue(type) : getZeroValue(kind);
            auto* global = new llvm::GlobalVariable(*TheModule, type, false, llvm::GlobalValue::InternalLinkage,
                                                    zero, info.name + "." + field->getName());
            info.fields[field->getName()] = {staticFieldCount++, kind, global, field->getAccess(), objectClass, &info};
        } else {
            info.fields[field->getName()] = {static_cast<unsigned>(fieldTypes.size()), kind, nullptr, field->getAccess(), objectClass, &info};
            fieldTypes.push_back(type);
        }
        info.fields[field->getName()].nullable = fieldType.nullable;
    }
    info.type = llvm::StructType::create(TheContext, fieldTypes, "class." + info.name);
    info.staticInitializer = llvm::Function::Create(llvm::FunctionType::get(Builder.getVoidTy(), false),
                                                    llvm::Function::ExternalLinkage, info.name + ".<clinit>", TheModule.get());
    info.zeroFields = llvm::Function::Create(llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false),
                                             llvm::Function::ExternalLinkage, info.name + ".<zero>", TheModule.get());

    for (const auto& method : node.getMethodImpls()) {
        const std::string methodName = info.name + "." + method->getName();
        const ClassInfo::Method candidate{nullptr, method.get(), &info};
        // A generic method is the only method of its name with its number of
        // parameters, in its class and its superclasses, so far: the class of
        // a call's result is known before code is generated (see
        // objectClassOf), and instances are never overridden.
        for (const ClassInfo::Method* other : lookupMethods(info, method->getName())) {
            if (other->params().size() == method->getParams().size() && (other->isGeneric() || candidate.isGeneric())) {
                logError(("Methods '" + describeSignature(other->owner->name + "." + method->getName(), *other) + "' and '"
                          + describeSignature(methodName, candidate) + "' take the same number of arguments, and one of them is "
                          "generic; a generic method can't have overloads or overrides with as many parameters, so far").c_str());
                return false;
            }
        }
        if (candidate.isGeneric()) {
            info.methods[method->getName()].push_back(candidate); // its instances are declared when calls need them
            continue;
        }
        const std::string signature = describeSignature(methodName, candidate);
        if (!checkTypeExists(method->getReturnType(), "the return type of method '" + methodName + "'")) {
            return false;
        }

        // An overload needs other parameter types than those of the class's
        // other overloads; an inherited method with the same ones is
        // overridden. Overloads with the same number of parameters return
        // the same class, or all a primitive type, so the class of a call's
        // result is known before its overload is chosen (see objectClassOf).
        for (const ClassInfo::Method& other : info.methods[method->getName()]) {
            if (sameParameterTypes(other.params(), method->getParams())) {
                logError(("Method '" + signature + "' is declared twice in class '" + info.name
                          + "'; return types never tell overloads apart").c_str());
                return false;
            }
        }
        const ClassInfo::Method* inherited = nullptr;
        for (const ClassInfo::Method* other : lookupMethods(*info.superclass, method->getName())) {
            if (sameParameterTypes(other->params(), method->getParams())) {
                inherited = other;
            }
        }
        if (inherited && !checkOverride(info, *method, *inherited)) {
            return false;
        }
        for (const ClassInfo::Method* other : lookupMethods(info, method->getName())) {
            const ValueType otherResult = valueTypeOf(other->ast->getReturnType());
            const ValueType result = valueTypeOf(method->getReturnType());
            if (other != inherited && other->params().size() == method->getParams().size()
                && (otherResult.objectClass != result.objectClass || otherResult.nullable != result.nullable
                    || (result.nullable && otherResult.kind != result.kind))) {
                logError(("Overloads '" + describeSignature(other->owner->name + "." + method->getName(), *other) + "' and '"
                          + signature + "' take the same number of arguments, so they must return the same class or "
                          "nullable type, or both a primitive type, so far").c_str());
                return false;
            }
        }

        llvm::Function* function = declareMethodFunction(info, *method);
        if (!function) {
            return false;
        }
        ClassInfo::Method& declared = info.methods[method->getName()].emplace_back(ClassInfo::Method{function, method.get(), &info});
        if (inherited) {
            declared.slot = inherited->slot;
            info.vtableFunctions[declared.slot] = function;
        } else if (!method->getIsStatic()) {
            declared.slot = static_cast<unsigned>(info.vtableFunctions.size());
            info.vtableFunctions.push_back(function);
        }
    }
    createVtable(info);
    return declareConstructor(node, info);
}

// Declares `Name.method(this, params)`, the function of method `method` of
// class `info`, after checking its parameter types; `functionName` replaces
// its name (for an instance of a generic method). Null on an error.
llvm::Function* CodeGenerator::declareMethodFunction(const ClassInfo& info, const MethodImplAST& method, const std::string& functionName) {
    const std::string methodName = functionName.empty() ? info.name + "." + method.getName() : functionName;
    llvm::Type* returnType = getLLVMType(method.getReturnType());
    if (!returnType) {
        logError("Unknown method return type");
        return nullptr;
    }
    std::vector<llvm::Type*> parameterTypes;
    if (!method.getIsStatic()) {
        parameterTypes.push_back(llvm::PointerType::getUnqual(TheContext)); // this
    }
    for (const auto& parameter : method.getParams()) {
        if (const auto* arrayType = dynamic_cast<const ArrayTypeAST*>(parameter->getType())) {
            const PrimitiveTypeAST* elementType = getPrimitiveType(arrayType->getElementType());
            if (!info.isApplication || !method.getIsStatic() || method.getName() != "main"
                || !elementType || elementType->getKind() != PrimitiveTypeAST::STR) {
                logError(("Method '" + methodName + "' has an array parameter; only main(str[] args) can have one so far").c_str());
                return nullptr;
            }
            parameterTypes.push_back(getRuntimeArrayType());
            continue;
        }
        if (!checkTypeExists(parameter->getType(), "parameter '" + parameter->getName() + "' of method '" + methodName + "'")) {
            return nullptr;
        }
        llvm::Type* parameterType = getLLVMType(parameter->getType());
        if (!parameterType || parameterType->isVoidTy()) {
            logError("Invalid method parameter type");
            return nullptr;
        }
        parameterTypes.push_back(parameterType);
    }

    llvm::FunctionType* functionType = llvm::FunctionType::get(returnType, parameterTypes, false);
    return llvm::Function::Create(functionType, llvm::Function::ExternalLinkage, methodName, TheModule.get());
}

// Declares `Name.<new>(this, params)` for each declared constructor, or for
// the implicit one. Constructors are overloads: their parameter types differ.
bool CodeGenerator::declareConstructor(ClassAST& node, ClassInfo& info) {
    if (node.getConstructors().empty()) {
        return declareConstructor(info, nullptr);
    }
    for (const auto& constructor : node.getConstructors()) {
        for (const ClassInfo::Method& other : info.constructors) {
            if (sameParameterTypes(other.params(), constructor->getParams())) {
                logError(("Constructor '" + describeSignature(info.name, other) + "' is declared twice in class '"
                          + info.name + "'").c_str());
                return false;
            }
        }
        if (!declareConstructor(info, constructor.get())) {
            return false;
        }
    }
    return true;
}

// Declares one constructor of class `info`: `constructor`, or the implicit
// one when it is null.
bool CodeGenerator::declareConstructor(ClassInfo& info, const MethodImplAST* constructor) {
    std::vector<llvm::Type*> parameterTypes = {llvm::PointerType::getUnqual(TheContext)}; // this
    if (constructor) {
        for (const auto& parameter : constructor->getParams()) {
            if (dynamic_cast<const ArrayTypeAST*>(parameter->getType())) {
                logError(("The constructor of class '" + info.name + "' has an array parameter; arrays can't be passed yet").c_str());
                return false;
            }
            if (!checkTypeExists(parameter->getType(), "parameter '" + parameter->getName() + "' of the constructor of class '"
                                                       + info.name + "'")) {
                return false;
            }
            parameterTypes.push_back(getLLVMType(parameter->getType()));
        }
    }
    llvm::FunctionType* functionType = llvm::FunctionType::get(Builder.getVoidTy(), parameterTypes, false);
    info.constructors.push_back({llvm::Function::Create(functionType, llvm::Function::ExternalLinkage, info.name + ".<new>",
                                                        TheModule.get()),
                                 constructor, &info});
    return true;
}

// Why a field needs a value before it can be read: "is a str, which has no
// zero value", or the same for an object.
std::string CodeGenerator::describeNoZeroValue(const ClassInfo::Field& field) const {
    return field.objectClass ? "holds an object of class '" + field.objectClass->name + "', which has no zero value"
                             : "is a str, which has no zero value";
}

// Generates the constructors declared by declareConstructor. Fields of types
// without a zero value (str and classes) that have no initializer must be
// assigned by the end of every constructor; a class without a declared
// constructor has an implicit one that only runs the superclass's
// constructor and the field initializers.
bool CodeGenerator::codegenConstructor(ClassAST& node, const ClassInfo& info, llvm::Function* fieldInitializer) {
    for (const ClassInfo::Method& constructor : info.constructors) {
        if (!codegenConstructor(node, info, constructor, fieldInitializer)) {
            return false;
        }
    }
    return true;
}

bool CodeGenerator::codegenConstructor(ClassAST& node, const ClassInfo& info, const ClassInfo::Method& declared,
                                       llvm::Function* fieldInitializer) {
    std::set<std::string> required;
    for (const auto& field : node.getFields()) {
        const ClassInfo::Field& layout = info.fields.at(field->getName());
        if (!layout.isStatic() && !field->getInitializer() && !layout.nullable
            && (layout.kind == PrimitiveTypeAST::STR || layout.objectClass)) {
            required.insert(field->getName());
        }
    }

    MethodImplAST* constructor = const_cast<MethodImplAST*>(declared.ast);
    const std::set<std::string> unassigned = constructor
        ? findUnassignedFields(constructor->getBody(), constructor->getParams(), required)
        : required;
    for (const auto& field : node.getFields()) {
        if (!unassigned.count(field->getName())) {
            continue;
        }
        const std::string start = "Field '" + field->getName() + "' of class '" + info.name + "' "
            + describeNoZeroValue(info.fields.at(field->getName()));
        logError((constructor ? start + ", so the constructor must assign it on every path"
                              : start + ": give it an initializer, or assign it in a constructor").c_str());
        return false;
    }

    if (constructor) {
        return codegenMethodBody(*constructor, declared.function, fieldInitializer) != nullptr;
    }
    llvm::Function* function = declared.function;
    function->getArg(0)->setName("this");
    Builder.SetInsertPoint(llvm::BasicBlock::Create(TheContext, "entry", function));
    ScopedValue<llvm::Function*> functionGuard(CurrentFunction, function);
    ScopedValue<llvm::Value*> thisGuard(CurrentThis, function->getArg(0));
    if (!codegenSuperConstructorCall(info, nullptr, true)) {
        return false;
    }
    Builder.CreateCall(fieldInitializer, {CurrentThis});
    Builder.CreateRetVoid();
    return !llvm::verifyFunction(*function, &llvm::errs());
}

// The start of the constructor of `info`: the superclass's constructor, with
// the arguments of `call` (a constructor's first statement, `super(args);`),
// or without arguments when there is no such call (in an implicit
// constructor, with `isImplicit`). The arguments can't use the object, whose
// fields aren't set up yet.
bool CodeGenerator::codegenSuperConstructorCall(const ClassInfo& info, const SuperCallStmtAST* call, bool isImplicit) {
    const ClassInfo& superclass = *info.superclass;
    static const std::vector<std::unique_ptr<ExprAST>> noArgs;
    const bool hasDefaultConstructor = std::any_of(superclass.constructors.begin(), superclass.constructors.end(),
                                                   [](const ClassInfo::Method& constructor) { return constructor.params().empty(); });
    if (!call && !hasDefaultConstructor) {
        const std::string start = isImplicit ? "Class '" + info.name + "' needs a constructor that starts with super(...)"
                                             : "The constructor of class '" + info.name + "' must start with super(...)";
        logError((start + ": class '" + superclass.name + "' has no constructor without parameters").c_str());
        return false;
    }

    std::vector<llvm::Value*> arguments = {CurrentThis};
    const ClassInfo::Method* constructor = nullptr;
    {
        ScopedValue<llvm::Value*> thisGuard(CurrentThis, nullptr);
        ScopedValue<bool> superGuard(InSuperArguments, true);
        constructor = codegenConstructorArguments(superclass, call ? call->getArgs() : noArgs, arguments);
    }
    if (!constructor) {
        return false;
    }
    if (constructor->function) {
        Builder.CreateCall(constructor->function, arguments);
    }
    return true;
}

// `Name.<zero>(this)`, which `new` runs before any constructor: stores the
// zero value of every instance field, the inherited ones included (an object
// field's is null: see loadField). So no constructor, initializer or method
// they call ever reads uninitialized memory.
bool CodeGenerator::codegenZeroFields(ClassAST& node, const ClassInfo& info) {
    llvm::Function* function = info.zeroFields;
    function->getArg(0)->setName("this");
    Builder.SetInsertPoint(llvm::BasicBlock::Create(TheContext, "entry", function));
    if (info.superclass->zeroFields) {
        Builder.CreateCall(info.superclass->zeroFields, {function->getArg(0)});
    }
    for (const auto& field : node.getFields()) {
        const ClassInfo::Field& layout = info.fields.at(field->getName());
        if (!layout.isStatic()) {
            llvm::Constant* zero = layout.nullable ? llvm::Constant::getNullValue(getNullableLLVMType(fieldValueType(layout)))
                                 : layout.objectClass ? llvm::ConstantPointerNull::get(Builder.getPtrTy()) : getZeroValue(layout.kind);
            Builder.CreateStore(zero, instanceFieldPointer(function->getArg(0), field->getName(), layout));
        }
    }
    Builder.CreateRetVoid();
    return !llvm::verifyFunction(*function, &llvm::errs());
}

// The field initializers of a class. For instance fields, `Name.<init>(this)`
// runs the initializers in declaration order, on fields that start at their
// zero value (see codegenZeroFields). For static fields, `Name.<clinit>()`
// runs the initializers of the static fields, which start at their zero value.
llvm::Function* CodeGenerator::codegenFieldInitializers(ClassAST& node, const ClassInfo& info, bool isStatic) {
    llvm::Function* function = info.staticInitializer;
    if (!isStatic) {
        llvm::FunctionType* functionType = llvm::FunctionType::get(
            Builder.getVoidTy(), {llvm::PointerType::getUnqual(TheContext)}, false);
        function = llvm::Function::Create(functionType, llvm::Function::ExternalLinkage,
                                          info.name + ".<init>", TheModule.get());
        function->getArg(0)->setName("this");
    }
    Builder.SetInsertPoint(llvm::BasicBlock::Create(TheContext, "entry", function));

    VariableScopeGuard scopeGuard(*this, true);
    ScopedValue<llvm::Function*> functionGuard(CurrentFunction, function);
    ScopedValue<llvm::Value*> thisGuard(CurrentThis, isStatic ? nullptr : function->getArg(0));
    ScopedValue<size_t> visibleGuard(VisibleFieldCount, 0);
    ScopedValue<bool> visibleStaticGuard(VisibleFieldsAreStatic, isStatic);

    for (const auto& field : node.getFields()) {
        const ClassInfo::Field& layout = info.fields.at(field->getName());
        if (layout.isStatic() != isStatic) {
            continue;
        }
        VisibleFieldCount = layout.index;
        if (!field->getInitializer()) {
            // An instance field can also be assigned by the constructor, which
            // checks that it is.
            if (isStatic && !layout.nullable && (layout.kind == PrimitiveTypeAST::STR || layout.objectClass)) {
                logError(("Static field '" + field->getName() + "' of class '" + info.name + "' "
                          + describeNoZeroValue(layout) + ": give it an initializer").c_str());
                return nullptr;
            }
            continue;
        }

        llvm::Value* value = nullptr;
        if (layout.nullable) {
            value = codegenNullableValue(*field->getInitializer(), fieldValueType(layout));
        } else if (layout.objectClass) {
            value = codegenObjectValue(*field->getInitializer(), *layout.objectClass);
        } else {
            value = codegenWithExpectedType(*field->getInitializer(), layout.kind);
            if (value) {
                value = convertImplicitly(value, layout.kind);
            }
        }
        if (!value) {
            return nullptr;
        }
        if (layout.objectClass) {
            storeObject(fieldPointer(field->getName(), layout), value);
        } else {
            Builder.CreateStore(value, fieldPointer(field->getName(), layout));
        }
    }

    Builder.CreateRetVoid();
    if (llvm::verifyFunction(*function, &llvm::errs())) {
        logError("Function verification failed");
        return nullptr;
    }
    return function;
}

// `System.Application.main(argc, argv)`, which the native entry point calls:
// runs the static field initializers of every class in declaration order,
// collects the command-line arguments (without the program name) in a str[],
// and calls main(args) of the class that lists Application. Without such a
// class there is no entry point, which only matters for an executable.
bool CodeGenerator::codegenApplicationEntry(const std::vector<std::unique_ptr<ClassAST>>& classes) {
    const ClassInfo* application = nullptr;
    for (const auto& classAST : classes) {
        const ClassInfo& info = Classes.at(classAST->getName());
        if (!info.isApplication) {
            continue;
        }
        if (application) {
            logError(("Class '" + info.name + "' lists Application, but class '" + application->name + "' already does").c_str());
            return false;
        }
        application = &info;
    }
    if (!application) {
        return true;
    }

    // main(str[] args) among the overloads of main: the only method with an
    // array parameter.
    const ClassInfo::Method* main = nullptr;
    if (application->methods.count("main")) {
        for (const ClassInfo::Method& overload : application->methods.at("main")) {
            if (overload.params().size() == 1 && dynamic_cast<const ArrayTypeAST*>(overload.params()[0]->getType())) {
                main = &overload;
            }
        }
    }
    const MethodImplAST* mainAST = main ? main->ast : nullptr;
    if (!mainAST || mainAST->getAccess() != Access::Public || !mainAST->getIsStatic() || mainAST->getParams().size() != 1
        || !dynamic_cast<const ArrayTypeAST*>(mainAST->getParams()[0]->getType())
        || !getPrimitiveType(mainAST->getReturnType())
        || getPrimitiveType(mainAST->getReturnType())->getKind() != PrimitiveTypeAST::VOID) {
        logError(("Class '" + application->name + "' lists Application, so it needs a method 'public static void main(str[] args)'").c_str());
        return false;
    }

    llvm::Type* pointerType = llvm::PointerType::getUnqual(TheContext);
    llvm::Function* entry = llvm::Function::Create(
        llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getInt32Ty(), pointerType}, false),
        llvm::Function::ExternalLinkage, "System.Application.main", TheModule.get());
    llvm::Value* argc = entry->getArg(0);
    llvm::Value* argv = entry->getArg(1);
    argc->setName("argc");
    argv->setName("argv");

    llvm::BasicBlock* entryBlock = llvm::BasicBlock::Create(TheContext, "entry", entry);
    llvm::BasicBlock* loopBlock = llvm::BasicBlock::Create(TheContext, "args.loop", entry);
    llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(TheContext, "args.body", entry);
    llvm::BasicBlock* doneBlock = llvm::BasicBlock::Create(TheContext, "args.done", entry);
    llvm::IRBuilder<> builder(entryBlock);

    for (const auto& classAST : classes) {
        builder.CreateCall(Classes.at(classAST->getName()).staticInitializer);
    }
    for (const auto& classAST : LateClasses) {
        builder.CreateCall(Classes.at(classAST->getName()).staticInitializer);
    }

    llvm::Value* argc64 = builder.CreateSExt(argc, builder.getInt64Ty());
    llvm::Value* count = builder.CreateSelect(builder.CreateICmpSGT(argc64, builder.getInt64(0)),
                                              builder.CreateSub(argc64, builder.getInt64(1)), builder.getInt64(0), "args.count");
    llvm::Value* elements = builder.CreateCall(getMallocFunction(), {builder.CreateMul(count, builder.getInt64(8))}, "args.elements");
    builder.CreateBr(loopBlock);

    builder.SetInsertPoint(loopBlock);
    llvm::PHINode* index = builder.CreatePHI(builder.getInt64Ty(), 2, "args.i");
    index->addIncoming(builder.getInt64(0), entryBlock);
    builder.CreateCondBr(builder.CreateICmpULT(index, count), bodyBlock, doneBlock);

    builder.SetInsertPoint(bodyBlock);
    llvm::Value* next = builder.CreateAdd(index, builder.getInt64(1), "args.next");
    llvm::Value* argument = builder.CreateLoad(pointerType, builder.CreateGEP(pointerType, argv, next), "arg");
    llvm::FunctionCallee strlenFunction = TheModule->getOrInsertFunction(
        "strlen", llvm::FunctionType::get(builder.getInt64Ty(), {pointerType}, false));
    llvm::Value* length = builder.CreateCall(strlenFunction, {argument}, "arg.length");
    llvm::Value* str = builder.CreateCall(getStrMakeFunction(), {argument, length}, "arg.str");
    builder.CreateStore(str, builder.CreateGEP(pointerType, elements, index));
    index->addIncoming(next, bodyBlock);
    builder.CreateBr(loopBlock);

    builder.SetInsertPoint(doneBlock);
    llvm::Value* args = llvm::UndefValue::get(getRuntimeArrayType());
    args = builder.CreateInsertValue(args, count, 0);
    args = builder.CreateInsertValue(args, elements, 1, "args");
    builder.CreateCall(main->function, {args});
    // Cycles that only main's variables reached are garbage now; objects that
    // static fields hold stay (see the memory docs).
    if (TheModule->getFunction("bp.release")) {
        builder.CreateCall(getCollectCyclesFunction());
    }
    builder.CreateRetVoid();
    return !llvm::verifyFunction(*entry, &llvm::errs());
}

bool CodeGenerator::codegenProgram(std::vector<std::unique_ptr<ClassAST>>& classes) {
    // Object, the root of every class, is built in: it has no members, and
    // its constructor does nothing. It holds the pointer to the vtable.
    ClassInfo& object = Classes["Object"];
    object.name = "Object";
    // The header of every object: the vtable pointer, the reference count and
    // the cycle collector's word (see initializeObjectHeader).
    object.type = llvm::StructType::create(TheContext, {Builder.getPtrTy(), Builder.getInt64Ty(), Builder.getInt64Ty()},
                                           "class.Object");
    object.constructors.push_back({nullptr, nullptr, &object});
    TypeNameMethod = std::make_unique<MethodImplAST>(Access::Public, std::make_unique<PrimitiveTypeAST>(PrimitiveTypeAST::STR),
                                                     "typeName", std::vector<std::unique_ptr<TypedIdentifierAST>>{},
                                                     std::vector<std::unique_ptr<StmtAST>>{}, false, true);
    object.methods["typeName"].push_back({nullptr, TypeNameMethod.get(), &object, NameSlot});
    object.vtableFunctions.resize(SuperSlot + 1);
    object.vtableFunctions[NameSlot] = llvm::cast<llvm::Constant>(createStrLiteral("Object"));
    // Object has no fields to release, so its drop function does nothing.
    llvm::Function* objectDrop = llvm::Function::Create(llvm::FunctionType::get(Builder.getVoidTy(), {Builder.getPtrTy()}, false),
                                                        llvm::Function::InternalLinkage, "Object.<drop>", TheModule.get());
    llvm::IRBuilder<>(llvm::BasicBlock::Create(TheContext, "entry", objectDrop)).CreateRetVoid();
    object.vtableFunctions[DropSlot] = objectDrop;
    object.vtableFunctions[DestroySlot] = objectDrop; // nor destructors to run
    object.vtableFunctions[ChildrenSlot] = objectDrop; // nor objects to visit
    object.vtableFunctions[SuperSlot] = llvm::ConstantPointerNull::get(Builder.getPtrTy());
    createVtable(object);

    // Every class exists before any member is declared, so members can have
    // the type of any class.
    for (const auto& classAST : classes) {
        if (classAST->getName() == "Object") {
            logError("Class 'Object' is built in, so it can't be declared");
            return false;
        }
        if (Classes.count(classAST->getName())) {
            logError(("Class '" + classAST->getName() + "' is declared twice").c_str());
            return false;
        }
        Classes[classAST->getName()].name = classAST->getName();
        Classes[classAST->getName()].instanceType = classAST->getInstanceType();
        ClassDeclarations[classAST->getName()] = classAST.get();
    }
    for (const auto& classAST : classes) {
        if (!resolveSupertypes(*classAST, Classes.at(classAST->getName()))) {
            return false;
        }
    }
    for (const auto& classAST : classes) {
        if (!declareClassAndSuperclasses(Classes.at(classAST->getName()))) {
            return false;
        }
    }

    for (const auto& classAST : classes) {
        if (!classAST->codegen(*this)) {
            return false;
        }
    }
    return codegenPendingBodies() && codegenApplicationEntry(classes);
}

// Generates the bodies of the instances of generic methods, and of the
// classes they brought along, that calls needed so far. Those bodies can
// need more.
bool CodeGenerator::codegenPendingBodies() {
    while (!PendingClassBodies.empty() || !PendingMethodBodies.empty()) {
        std::vector<ClassAST*> classes;
        classes.swap(PendingClassBodies);
        for (ClassAST* classAST : classes) {
            if (!classAST->codegen(*this)) {
                return false;
            }
        }
        std::vector<const ClassInfo::Method*> methods;
        methods.swap(PendingMethodBodies);
        for (const ClassInfo::Method* method : methods) {
            ScopedValue<const ClassInfo*> classGuard(CurrentClass, method->owner);
            if (!codegenMethodBody(const_cast<MethodImplAST&>(*method->ast), method->function)) {
                logError(("In '" + method->function->getName().str() + "', the instance of a generic method that a call needs").c_str());
                return false;
            }
        }
    }
    return true;
}

// Generates the field initializers and method bodies of a class declared by
// codegenProgram.
llvm::Value* CodeGenerator::visit(ClassAST& node) {
    const ClassInfo& info = Classes.at(node.getName());
    ScopedValue<const ClassInfo*> classGuard(CurrentClass, &info);

    if (!codegenZeroFields(node, info) || !codegenDropFunction(info) || !codegenChildrenFunction(info)
        || !codegenFieldInitializers(node, info, true)) {
        return nullptr;
    }
    llvm::Function* instanceInitializers = codegenFieldInitializers(node, info, false);
    if (!instanceInitializers || !codegenConstructor(node, info, instanceInitializers)) {
        return nullptr;
    }

    for (const auto& method : node.getMethodImpls()) {
        if (method->getTypeParameters().empty() && !method->codegen(*this)) {
            return nullptr;
        }
    }
    if (node.getDestructor() && !codegenMethodBody(*node.getDestructor(), info.destructor)) {
        return nullptr;
    }
    return instanceInitializers;
}
