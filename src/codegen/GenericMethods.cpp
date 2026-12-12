// Generic methods, compiled by monomorphization: a call infers the type
// arguments of a generic method from the types of its arguments, and calls
// the instance for them. The parser makes each instance by parsing the
// method again with its type parameters replaced; it is declared when a call
// first needs it, and its body is generated after the bodies before it (see
// codegenPendingBodies). Instances aren't virtual: a generic method can't be
// overridden, so far.
//
// The class of a call's result must be known before code is generated (see
// objectClassOf), so a call's type arguments are also inferred from what is
// known of its arguments without generating them; see staticGenericInstance.

#include <algorithm>
#include <functional>

#include "CodeGenerator.hpp"
#include "ConstantExpression.hpp"

// The type of a value as a type AST: `Box<i32>` with its type arguments for
// an instance of a generic class.
std::unique_ptr<TypeAST> CodeGenerator::typeOfValue(const ValueType& type) const {
    std::unique_ptr<TypeAST> result = type.objectClass ? typeOfClass(*type.objectClass)
                                                       : std::make_unique<PrimitiveTypeAST>(type.kind);
    if (type.nullable) {
        result = std::make_unique<NullableTypeAST>(std::move(result));
    }
    return result;
}

std::unique_ptr<TypeAST> CodeGenerator::typeOfClass(const ClassInfo& info) const {
    if (info.elementType) {
        return std::make_unique<ArrayTypeAST>(cloneType(*info.elementType));
    }
    if (info.instanceType) {
        return cloneType(*info.instanceType);
    }
    return std::make_unique<ClassTypeAST>(info.name);
}

// The type arguments of generic method `method` that a call with arguments of
// the types `arguments` gives. Each parameter type that mentions a type
// parameter, as `T`, `T?`, `T[]` or `Box<T>`, takes it from its argument's type; a
// constant argument only gives a type parameter that no non-constant argument
// gives.
// Two arguments that give a type parameter different types give it the one
// the other reaches, as f64 for i32 and f64, or a class for its subclass.
// Unknown when an argument whose kind isn't known gives one; reports why it
// failed if `report`. Whether the arguments then fit the instance's
// parameters is checked like for any call.
CodeGenerator::Inference CodeGenerator::inferTypeArguments(const ClassInfo::Method& method,
                                                           const std::vector<InferenceArgument>& arguments,
                                                           std::vector<std::unique_ptr<TypeAST>>& typeArguments, bool report) {
    const std::vector<std::string>& parameters = method.ast->getTypeParameters();
    const std::string methodName = method.owner->name + "." + method.ast->getName();
    typeArguments.clear();
    typeArguments.resize(parameters.size());
    std::vector<bool> unknown(parameters.size(), false);
    std::vector<bool> fromConstant(parameters.size(), false); // only constants gave it so far
    if (arguments.size() != method.params().size()) {
        if (report) {
            logError(("Method '" + methodName + "' takes " + std::to_string(method.params().size()) + " argument(s), but "
                      + std::to_string(arguments.size()) + " were given").c_str());
        }
        return Inference::Failed;
    }

    // The type of a class type's class, or null.
    auto classNamed = [&](const TypeAST& type) -> const ClassInfo* {
        const auto* classType = dynamic_cast<const ClassTypeAST*>(&type);
        auto found = classType ? Classes.find(classType->getName()) : Classes.end();
        return found == Classes.end() ? nullptr : &found->second;
    };
    // The type that both `a` and `b` reach, or null.
    std::function<std::unique_ptr<TypeAST>(const TypeAST&, const TypeAST&)> common = [&](const TypeAST& a, const TypeAST& b)
        -> std::unique_ptr<TypeAST> {
        const auto* nullableA = dynamic_cast<const NullableTypeAST*>(&a);
        const auto* nullableB = dynamic_cast<const NullableTypeAST*>(&b);
        if (nullableA || nullableB) {
            auto inner = common(nullableA ? *nullableA->getInner() : a, nullableB ? *nullableB->getInner() : b);
            return inner ? std::make_unique<NullableTypeAST>(std::move(inner)) : nullptr;
        }
        if (sameType(&a, &b)) {
            return cloneType(a);
        }
        const auto* primitiveA = dynamic_cast<const PrimitiveTypeAST*>(&a);
        const auto* primitiveB = dynamic_cast<const PrimitiveTypeAST*>(&b);
        if (primitiveA && primitiveB) {
            if (isLosslessWidening(primitiveA->getKind(), primitiveB->getKind())) {
                return cloneType(b);
            }
            if (isLosslessWidening(primitiveB->getKind(), primitiveA->getKind())) {
                return cloneType(a);
            }
            return nullptr;
        }
        const ClassInfo* classA = classNamed(a);
        const ClassInfo* classB = classNamed(b);
        if (classA && classB) {
            if (isSubclassOf(classA, *classB)) {
                return cloneType(b);
            }
            if (isSubclassOf(classB, *classA)) {
                return cloneType(a);
            }
        }
        return nullptr;
    };

    bool failed = false;
    auto bind = [&](size_t index, const InferenceArgument& argument, const TypeAST* type) {
        if (argument.unknownKind) {
            unknown[index] = !typeArguments[index];
            return;
        }
        if (!typeArguments[index]) {
            typeArguments[index] = cloneType(*type);
            unknown[index] = false;
            fromConstant[index] = argument.isConstant;
            return;
        }
        if (argument.isConstant && !fromConstant[index]) {
            return; // the type a non-constant argument gave stays
        }
        auto merged = common(*typeArguments[index], *type);
        if (!merged) {
            if (report) {
                logError(("Type parameter '" + parameters[index] + "' of method '" + methodName + "' can't stand for both "
                          + spellType(*typeArguments[index]) + " and " + spellType(*type)).c_str());
            }
            failed = true;
            return;
        }
        typeArguments[index] = std::move(merged);
    };
    // Matches parameter type `parameter` against argument type `type`.
    std::function<void(const TypeAST&, const TypeAST*, const InferenceArgument&)> unify =
        [&](const TypeAST& parameter, const TypeAST* type, const InferenceArgument& argument) {
        if (const auto* nullable = dynamic_cast<const NullableTypeAST*>(&parameter)) {
            const auto* nullableType = dynamic_cast<const NullableTypeAST*>(type);
            unify(*nullable->getInner(), nullableType ? nullableType->getInner() : type, argument);
            return;
        }
        if (const auto* array = dynamic_cast<const ArrayTypeAST*>(&parameter)) {
            if (const auto* arrayType = dynamic_cast<const ArrayTypeAST*>(type)) {
                unify(*array->getElementType(), arrayType->getElementType(), argument);
            }
            return;
        }
        const auto* classType = dynamic_cast<const ClassTypeAST*>(&parameter);
        if (!classType) {
            return;
        }
        const auto index = std::find(parameters.begin(), parameters.end(), classType->getName());
        if (index != parameters.end()) {
            bind(static_cast<size_t>(index - parameters.begin()), argument, type);
            return;
        }
        // `Box<T>`: the instance of Box that the argument's class is, or extends.
        if (classType->getGenericName().empty() || !type) {
            return;
        }
        for (const ClassInfo* info = classNamed(*type); info; info = info->superclass) {
            if (info->instanceType && info->instanceType->getGenericName() == classType->getGenericName()) {
                for (size_t i = 0; i < classType->getTypeArguments().size(); ++i) {
                    unify(*classType->getTypeArguments()[i], info->instanceType->getTypeArguments()[i].get(), argument);
                }
                return;
            }
        }
    };

    // Constants last, so they only give what nothing else does.
    for (bool constants : {false, true}) {
        for (size_t i = 0; i < arguments.size(); ++i) {
            const InferenceArgument& argument = arguments[i];
            if (argument.isConstant == constants && (argument.type || argument.unknownKind)) {
                unify(*method.params()[i]->getType(), argument.type.get(), argument);
            }
        }
    }
    if (failed) {
        return Inference::Failed;
    }
    for (size_t i = 0; i < parameters.size(); ++i) {
        if (typeArguments[i]) {
            continue;
        }
        if (unknown[i]) {
            return Inference::Unknown;
        }
        if (report) {
            logError(("The arguments don't tell what type parameter '" + parameters[i] + "' of method '" + methodName
                      + "' stands for; it must be the type of a parameter that is given a typed value").c_str());
        }
        return Inference::Failed;
    }
    return Inference::Inferred;
}

// The instance of generic method `method` for `typeArguments`, declared the
// first time it is needed. Null on an error.
const CodeGenerator::ClassInfo::Method* CodeGenerator::instantiateGenericMethod(const ClassInfo::Method& method,
                                                                                const std::vector<std::unique_ptr<TypeAST>>& typeArguments) {
    std::string spelled;
    for (const auto& argument : typeArguments) {
        spelled += (spelled.empty() ? "" : ", ") + spellType(*argument);
    }
    const auto key = std::make_pair(method.ast, spelled);
    if (auto known = MethodInstances.find(key); known != MethodInstances.end()) {
        return known->second.function ? &known->second : nullptr;
    }
    // Declared before its body is parsed, so a recursive call finds it; it
    // stays without a function if the instance has an error.
    ClassInfo::Method& instance = MethodInstances[key];
    instance.owner = method.owner;
    instance.isInstance = true;

    const std::string instanceName = method.owner->name + "." + method.ast->getName() + "<" + spelled + ">";
    std::vector<std::unique_ptr<ClassAST>> newClasses;
    std::unique_ptr<MethodImplAST> ast = InstantiateMethod(*method.ast, typeArguments, instanceName, newClasses);
    if (!ast) {
        return nullptr;
    }
    // Declaring adds functions and types to the module, not code where the call is.
    llvm::IRBuilderBase::InsertPointGuard insertPointGuard(Builder);
    if (!addLateClasses(newClasses)
        || !checkTypeExists(ast->getReturnType(), "the return type of method '" + instanceName + "'")) {
        return nullptr;
    }
    llvm::Function* function = declareMethodFunction(*method.owner, *ast, instanceName);
    if (!function) {
        return nullptr;
    }
    instance.ast = ast.get();
    instance.function = function;
    MethodInstanceASTs.push_back(std::move(ast));
    PendingMethodBodies.push_back(&instance);
    return &instance;
}

// Adds the instances of generic classes that an instance of a generic method
// uses first: they are declared now, and their bodies generated later.
bool CodeGenerator::addLateClasses(std::vector<std::unique_ptr<ClassAST>>& classes) {
    for (const auto& classAST : classes) {
        if (Classes.count(classAST->getName())) {
            logError(("Class '" + classAST->getName() + "' is declared twice").c_str());
            return false;
        }
        ClassInfo& info = Classes[classAST->getName()];
        info.name = classAST->getName();
        info.instanceType = classAST->getInstanceType();
        ClassDeclarations[classAST->getName()] = classAST.get();
    }
    for (const auto& classAST : classes) {
        if (!resolveSupertypes(*classAST, Classes.at(classAST->getName()))) {
            return false;
        }
    }
    for (auto& classAST : classes) {
        if (!declareClassAndSuperclasses(Classes.at(classAST->getName()))) {
            return false;
        }
        PendingClassBodies.push_back(classAST.get());
        LateClasses.push_back(std::move(classAST));
    }
    classes.clear();
    return true;
}

// The method a call of `call` on class `owner` runs, as far as the class of
// its result goes: overloads with as many parameters as there are arguments
// return the same class (see declareClassMembers), so any of them tells,
// unless it is generic, when the instance the arguments give tells. Null if
// there is none, or if the arguments' types aren't known well enough yet.
const CodeGenerator::ClassInfo::Method* CodeGenerator::sizedMethod(const CallExprAST& call, const ClassInfo& owner) {
    for (const ClassInfo::Method* method : lookupMethods(owner, call.getName())) {
        if (method->params().size() != call.getArgs().size()) {
            continue;
        }
        if (!method->isGeneric()) {
            return method;
        }
        bool unknown = false;
        return staticGenericInstance(*method, call.getArgs(), unknown);
    }
    return nullptr;
}

// The instance of generic method `method` that a call with `args` runs, from
// what is known of the arguments' types without generating them. Null, with
// `unknown` set, when an argument's type isn't known well enough; null when
// the call has an error, which generating it reports.
const CodeGenerator::ClassInfo::Method* CodeGenerator::staticGenericInstance(const ClassInfo::Method& method,
                                                                             const std::vector<std::unique_ptr<ExprAST>>& args,
                                                                             bool& unknown) {
    std::vector<InferenceArgument> arguments(args.size());
    for (size_t i = 0; i < args.size(); ++i) {
        ExprAST& arg = *args[i];
        InferenceArgument& argument = arguments[i];
        if (isNullLiteral(&arg)) {
            continue;
        }
        if (std::optional<ValueType> nullable = nullableTypeOfExpr(arg)) {
            argument.type = typeOfValue(*nullable);
            continue;
        }
        const ConstantResult constant = evaluateConstantExpression(arg);
        if (constant.state == ConstantResult::Error) {
            return nullptr;
        }
        if (constant.state == ConstantResult::Value) {
            argument.type = std::make_unique<PrimitiveTypeAST>(defaultConstantKind(constant.value));
            argument.isConstant = true;
        } else if (const ClassInfo* objectClass = objectClassOf(arg)) {
            argument.type = typeOfClass(*objectClass);
        } else if (std::optional<PrimitiveTypeAST::PrimitiveKind> kind = staticPrimitiveKind(arg)) {
            argument.type = std::make_unique<PrimitiveTypeAST>(*kind);
        } else {
            argument.unknownKind = true;
        }
    }
    std::vector<std::unique_ptr<TypeAST>> typeArguments;
    const Inference inference = inferTypeArguments(method, arguments, typeArguments, false);
    unknown = inference == Inference::Unknown;
    return inference == Inference::Inferred ? instantiateGenericMethod(method, typeArguments) : nullptr;
}

// The kind of the primitive value of `expr`, as far as it is known without
// generating it.
std::optional<PrimitiveTypeAST::PrimitiveKind> CodeGenerator::staticPrimitiveKind(ExprAST& expr) {
    const ConstantResult constant = evaluateConstantExpression(expr);
    if (constant.state == ConstantResult::Value) {
        return defaultConstantKind(constant.value);
    }
    if (dynamic_cast<StrExprAST*>(&expr)) {
        return PrimitiveTypeAST::STR;
    }
    if (dynamic_cast<BoolExprAST*>(&expr)) {
        return PrimitiveTypeAST::BOOL;
    }
    if (dynamic_cast<CharExprAST*>(&expr)) {
        return PrimitiveTypeAST::CHAR;
    }
    if (const auto* identifier = dynamic_cast<const IdentifierExprAST*>(&expr)) {
        PrimitiveTypeAST::PrimitiveKind kind;
        if (getNamedValue(identifier->getName())) {
            return getNamedPrimitiveKind(identifier->getName(), kind) ? std::optional(kind) : std::nullopt;
        }
        const ClassInfo::Field* field = findField(identifier->getName());
        return field && !field->objectClass && !field->nullable ? std::optional(field->kind) : std::nullopt;
    }
    if (auto* member = dynamic_cast<MemberExprAST*>(&expr)) {
        const ClassInfo* owner = nullptr;
        bool isClassName = false;
        if (!memberOwnerOf(*member->getOperand(), owner, isClassName)) {
            return std::nullopt;
        }
        const ClassInfo::Field* field = lookupField(*owner, member->getMember());
        return field && !field->objectClass && !field->nullable ? std::optional(field->kind) : std::nullopt;
    }
    if (auto* element = dynamic_cast<IndexExprAST*>(&expr)) {
        if (std::optional<ValueType> type = elementTypeOf(*element)) {
            return !type->objectClass && !type->nullable ? std::optional(type->kind) : std::nullopt;
        }
        const std::optional<PrimitiveTypeAST::PrimitiveKind> operand = staticPrimitiveKind(*element->getOperand());
        return operand == PrimitiveTypeAST::STR ? std::optional(PrimitiveTypeAST::CHAR) : std::nullopt;
    }
    if (auto* cast = dynamic_cast<CastExprAST*>(&expr)) {
        const PrimitiveTypeAST* type = getPrimitiveType(cast->getType());
        return type ? std::optional(type->getKind()) : std::nullopt;
    }
    if (auto* call = dynamic_cast<CallExprAST*>(&expr)) {
        const ClassInfo* owner = CurrentClass;
        bool isClassName = false;
        if (call->getName()[0] == '~' || (call->getReceiver() && !memberOwnerOf(*call->getReceiver(), owner, isClassName)) || !owner) {
            return std::nullopt;
        }
        // The overloads with as many parameters must agree.
        std::optional<PrimitiveTypeAST::PrimitiveKind> kind;
        for (const ClassInfo::Method* method : lookupMethods(*owner, call->getName())) {
            if (method->params().size() != call->getArgs().size()) {
                continue;
            }
            bool unknown = false;
            const ClassInfo::Method* called = method->isGeneric() ? staticGenericInstance(*method, call->getArgs(), unknown) : method;
            if (!called) {
                return std::nullopt;
            }
            const ValueType result = valueTypeOf(called->ast->getReturnType());
            if (result.objectClass || result.nullable || (kind && *kind != result.kind)) {
                return std::nullopt;
            }
            kind = result.kind;
        }
        return kind;
    }
    if (auto* unary = dynamic_cast<UnaryExprAST*>(&expr)) {
        if (unary->getOp() == UnaryExprAST::LOGICAL_NOT) {
            return PrimitiveTypeAST::BOOL;
        }
        return staticPrimitiveKind(*unary->getOperand());
    }
    if (auto* binary = dynamic_cast<BinaryExprAST*>(&expr)) {
        switch (binary->getOp()) {
            case BinaryExprAST::EQUAL:
            case BinaryExprAST::NOT_EQUAL:
            case BinaryExprAST::LESS_THAN:
            case BinaryExprAST::LESS_EQUAL:
            case BinaryExprAST::GREATER_THAN:
            case BinaryExprAST::GREATER_EQUAL:
            case BinaryExprAST::LOGICAL_AND:
            case BinaryExprAST::LOGICAL_OR:
                return PrimitiveTypeAST::BOOL;
            case BinaryExprAST::SHIFT_LEFT:
            case BinaryExprAST::SHIFT_RIGHT:
                return staticPrimitiveKind(*binary->getLHS());
            default:
                break;
        }
        // A constant operand takes the other operand's type; otherwise the
        // narrower one widens to the other's.
        const bool leftConstant = evaluateConstantExpression(*binary->getLHS()).state == ConstantResult::Value;
        const bool rightConstant = evaluateConstantExpression(*binary->getRHS()).state == ConstantResult::Value;
        const auto left = staticPrimitiveKind(*binary->getLHS());
        const auto right = staticPrimitiveKind(*binary->getRHS());
        if (!left || !right) {
            return std::nullopt;
        }
        if (*left == PrimitiveTypeAST::STR || *right == PrimitiveTypeAST::STR) {
            return binary->getOp() == BinaryExprAST::PLUS ? std::optional(PrimitiveTypeAST::STR) : std::nullopt;
        }
        if (leftConstant != rightConstant) {
            return leftConstant ? right : left;
        }
        if (*left == *right || isLosslessWidening(*left, *right)) {
            return right;
        }
        return isLosslessWidening(*right, *left) ? left : std::nullopt;
    }
    return std::nullopt;
}
