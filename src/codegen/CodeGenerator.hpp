#pragma once

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>
#include <llvm/IR/Type.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <optional>
#include <set>
#include <vector>

#include "../ast/exprAST.hpp"
#include "../ast/stmtAST.hpp"
#include "../ast/classAST.hpp"
#include "../ast/commonAST.hpp"

struct ConstantValue;

// Whether `kind` is one of the integer types, signed or unsigned.
bool isIntegerPrimitiveKind(PrimitiveTypeAST::PrimitiveKind kind);

class CodeGenerator {
public:
    CodeGenerator();
    ~CodeGenerator() = default;

    // Visitor methods for expression AST nodes
    llvm::Value* visit(IntegerExprAST& node);
    llvm::Value* visit(FloatExprAST& node);
    llvm::Value* visit(BoolExprAST& node);
    llvm::Value* visit(CharExprAST& node);
    llvm::Value* visit(StrExprAST& node);
    llvm::Value* visit(IdentifierExprAST& node);
    llvm::Value* visit(BinaryExprAST& node);
    llvm::Value* visit(UnaryExprAST& node);
    llvm::Value* visit(CastExprAST& node);
    llvm::Value* visit(CallExprAST& node);
    llvm::Value* visit(NewExprAST& node);
    llvm::Value* visit(ThisExprAST& node);
    llvm::Value* visit(SuperExprAST& node);
    llvm::Value* visit(SuperCallStmtAST& node);

    // Visitor methods for statement AST nodes
    llvm::Value* visit(VarDeclStmtAST& node);
    llvm::Value* visit(AssignmentStmtAST& node);
    llvm::Value* visit(IfStmtAST& node);
    llvm::Value* visit(WhileStmtAST& node);
    llvm::Value* visit(BlockStmtAST& node);
    llvm::Value* visit(PrintStmtAST& node);
    llvm::Value* visit(DoWhileStmtAST& node);
    llvm::Value* visit(ForStmtAST& node);
    llvm::Value* visit(RangeForStmtAST& node);
    llvm::Value* visit(ForEachStmtAST& node);
    llvm::Value* visit(SwitchStmtAST& node);
    llvm::Value* visit(BreakStmtAST& node);
    llvm::Value* visit(ContinueStmtAST& node);
    llvm::Value* visit(ReturnStmtAST& node);
    llvm::Value* visit(CallStmtAST& node);

    // Visitor methods for array AST nodes
    llvm::Value* visit(ArrayLiteralExprAST& node);
    llvm::Value* visit(ArrayNewExprAST& node);
    llvm::Value* visit(IndexExprAST& node);
    llvm::Value* visit(MemberExprAST& node);
    llvm::Value* visit(NullExprAST& node);
    llvm::Value* visit(TypeTestExprAST& node);
    llvm::Value* visit(PlaceholderExprAST& node);
    llvm::Value* visit(SafeNavExprAST& node);
    llvm::Value* visit(CoalesceExprAST& node);
    llvm::Value* visit(SafeCallStmtAST& node);
    llvm::Value* visit(IndexAssignStmtAST& node);

    // Visitor methods for class/program AST nodes
    llvm::Value* visit(MethodImplAST& node);
    llvm::Value* visit(ClassAST& node);

    // Declares the members of every class, then generates their code.
    bool codegenProgram(std::vector<std::unique_ptr<ClassAST>>& classes);

    // Parses generic method `method` again for the instance `instanceName`
    // ("C.max<i32>"), with its type parameters standing for `typeArguments`,
    // and adds the instances of generic classes it uses for the first time to
    // `newClasses`. Null on an error. The parser provides it.
    using MethodInstantiator = std::function<std::unique_ptr<MethodImplAST>(
        const MethodImplAST& method, const std::vector<std::unique_ptr<TypeAST>>& typeArguments, const std::string& instanceName,
        std::vector<std::unique_ptr<ClassAST>>& newClasses)>;
    void setMethodInstantiator(MethodInstantiator instantiator) { InstantiateMethod = std::move(instantiator); }

    // Utility methods
    llvm::LLVMContext& getContext() { return TheContext; }
    llvm::IRBuilder<>& getBuilder() { return Builder; }
    llvm::Module* getModule() { return TheModule.get(); }
    std::unique_ptr<llvm::Module> takeModule();
    void dumpIR() const;
    
    void setNamedValue(const std::string& name, llvm::AllocaInst* value);
    llvm::AllocaInst* getNamedValue(const std::string& name);

private:
    llvm::LLVMContext TheContext;
    llvm::IRBuilder<> Builder;
    std::unique_ptr<llvm::Module> TheModule;
    std::map<std::string, llvm::AllocaInst*> NamedValues;
    std::map<std::string, PrimitiveTypeAST::PrimitiveKind> NamedPrimitiveKinds;
    std::map<const llvm::Value*, PrimitiveTypeAST::PrimitiveKind> ValuePrimitiveKinds;
    // Variables that hold an object, by its class name.
    std::map<std::string, std::string> NamedClasses;
    llvm::Function* CurrentFunction;

    // Innermost-last stack of the blocks `break` and `continue` jump to.
    // A switch pushes a target without a continue block, so `continue` inside
    // a switch goes to the enclosing loop.
    // The slots every vtable starts with, before those of the methods.
    enum VtableSlot : unsigned {
        NameSlot = 0, // the class's name, the str that Object's typeName() returns
        DropSlot = 1, // `Name.<drop>(this)`, which destroys an object of the class
        DestroySlot = 2, // `Name.<destroy>(this)`, which runs its destructors: see codegenDestructorCall
        ChildrenSlot = 3, // `Name.<children>(this)`, for the cycle collector: see codegenChildrenFunction
        SuperSlot = 4, // the vtable of the superclass, null for Object's: tells which classes an object belongs to
    };
    // The destruction state of an object of a class with a destructor.
    enum DestructionState : uint8_t { Alive = 0, Destroying = 1, Destroyed = 2 };

    struct ClassInfo;
    // What the declared type of a variable, field, parameter or method result
    // is: an object of `objectClass`, or else a primitive value of `kind`
    // (VOID for a method without a result); with `nullable`, that type or
    // null (`T?`: see NullSafety.cpp).
    struct ValueType {
        const ClassInfo* objectClass = nullptr;
        PrimitiveTypeAST::PrimitiveKind kind = PrimitiveTypeAST::VOID;
        bool nullable = false;
    };

    struct JumpTargets {
        llvm::BasicBlock* breakBlock;
        llvm::BasicBlock* continueBlock;
        // How many object scopes enclose the loop or switch: a jump out of
        // it releases the objects of the scopes inside.
        size_t objectScopeDepth;
    };
    // The local variables and parameters holding objects, by scope, in the
    // function being generated: leaving a scope releases them (see
    // releaseObjectScopes).
    std::vector<std::vector<llvm::AllocaInst*>> ObjectScopes;
    std::vector<JumpTargets> JumpTargetStack;

    // Restores the variable maps when it goes out of scope, so variables
    // declared in a loop header or body are only visible inside the loop.
    class VariableScopeGuard;
    // Keeps a loop or switch from narrowing what it assigns: see NarrowingScope.
    class NarrowingScope;

    // The local variables and parameters of a nullable type, by name, and
    // those of them a null test or an assignment showed to hold a value
    // here: see conditionNarrowing.
    std::map<std::string, ValueType> NamedNullableTypes;
    std::set<std::string> NarrowedVariables;
    // The value of the operand of each `?.` being generated, which its
    // member access uses: see SafeNavExprAST.
    struct BoundValue {
        llvm::Value* value;
        ValueType type;
    };
    std::map<const PlaceholderExprAST*, BoundValue> BoundPlaceholders;

    // A class: the layout of its objects, its methods and its constructor.
    // They are declared before any body is generated, so they can refer to
    // each other in any order.
    struct ClassInfo {
        struct Field {
            // The position in the object for an instance field; the position
            // among the static fields for a static one.
            unsigned index;
            PrimitiveTypeAST::PrimitiveKind kind;
            llvm::GlobalVariable* global = nullptr; // set for a static field
            Access access = Access::Private;
            // The class of the object the field holds; null for a primitive
            // field, whose `kind` is then its type.
            const ClassInfo* objectClass = nullptr;
            const ClassInfo* owner = nullptr; // the class that declares it
            bool nullable = false; // of a type T?, which holds null until assigned
            bool isStatic() const { return global != nullptr; }
        };
        struct Method {
            llvm::Function* function = nullptr; // null for Object's constructor, which does nothing
            const MethodImplAST* ast = nullptr; // null for an implicit constructor
            const ClassInfo* owner = nullptr; // the class that declares it
            // An instance method's place in the vtable of its class, which
            // an override takes over.
            unsigned slot = 0;
            // An instance of a generic method, called without dispatch.
            bool isInstance = false;
            bool isStatic() const { return ast->getIsStatic(); }
            // A generic method has no function of its own, only instances:
            // see GenericMethods.cpp.
            bool isGeneric() const { return ast && !ast->getTypeParameters().empty(); }
            const std::vector<std::unique_ptr<TypedIdentifierAST>>& params() const;
            // An implicit constructor is public.
            Access access() const { return ast ? ast->getAccess() : Access::Public; }
        };
        std::string name;
        // `Box<i32>` with its type arguments, for an instance of a generic class.
        const ClassTypeAST* instanceType = nullptr;
        bool isApplication = false;
        bool isAbstract = false;
        bool isFinal = false;
        // Every class but Object has one: Object when it lists none. Its
        // fields come first in `type`, so an object of this class is also
        // one of the superclass.
        const ClassInfo* superclass = nullptr;
        // The fields and the object's layout, including inherited fields;
        // null until declareClassMembers has run.
        llvm::StructType* type = nullptr;
        llvm::Function* staticInitializer = nullptr;
        // The implementation of every instance method, by slot, in
        // `Name.<vtable>`; every object starts with a pointer to the vtable
        // of its class. See codegenCall. The slots before the methods' hold
        // what every class has: see VtableSlot.
        std::vector<llvm::Constant*> vtableFunctions;
        llvm::GlobalVariable* vtable = nullptr;
        // `Name.<drop>(this)`, in its vtable slot: see codegenDropFunction.
        llvm::Function* drop = nullptr;
        // `Name.<children>(this)`, in its vtable slot: see codegenChildrenFunction.
        llvm::Function* children = nullptr;
        // `Name.~Name(this)`, the class's own destructor, and its declaration;
        // null without one.
        llvm::Function* destructor = nullptr;
        const MethodImplAST* destructorDeclaration = nullptr;
        // `Name.<destroy>(this)`, which runs the class's destructor and then
        // those of its superclasses: see codegenDestroyFunction. Null without
        // an own destructor.
        llvm::Function* destroy = nullptr;
        // The index of the object's DestructionState, an i8 field that the
        // first class with a destructor adds; -1 when no class in the chain
        // has one.
        int stateIndex = -1;
        // `Name.<zero>(this)`: see codegenZeroFields. Null for Object.
        llvm::Function* zeroFields = nullptr;
        // The members the class declares itself, with the overloads of each
        // method name in declaration order; see lookupField and lookupMethods
        // for inherited ones.
        std::map<std::string, Field> fields;
        std::map<std::string, std::vector<Method>> methods;
        // For an array class `T[]` (see Arrays.cpp): T, as a value type and
        // as written.
        std::optional<ValueType> element;
        const TypeAST* elementType = nullptr;
        bool isArray() const { return element.has_value(); }
        // `Name.<new>(this, params)`, one per declared constructor, or else
        // the implicit one: runs the superclass's constructor, the field
        // initializers, then the constructor's body.
        std::vector<Method> constructors;
    };
    std::map<std::string, ClassInfo> Classes;
    // The element types of the array classes: see arrayClassOf.
    std::vector<std::unique_ptr<TypeAST>> ArrayElementTypes;
    // The declaration of each class, by name.
    std::map<std::string, ClassAST*> ClassDeclarations;
    // Generic methods: see GenericMethods.cpp. The instances made so far, by
    // generic method and type arguments, and what they brought along: the
    // instances of generic classes they use first. Their bodies are generated
    // after those of the classes before them.
    MethodInstantiator InstantiateMethod;
    std::map<std::pair<const MethodImplAST*, std::string>, ClassInfo::Method> MethodInstances;
    std::vector<std::unique_ptr<MethodImplAST>> MethodInstanceASTs;
    std::vector<std::unique_ptr<ClassAST>> LateClasses;
    std::vector<ClassAST*> PendingClassBodies;
    std::vector<const ClassInfo::Method*> PendingMethodBodies;
    // `public final str typeName()` of Object: see codegenTypeName.
    std::unique_ptr<MethodImplAST> TypeNameMethod;

    // The class whose methods are being generated, and the object they run on
    // (null in static methods and static field initializers).
    const ClassInfo* CurrentClass = nullptr;
    llvm::Value* CurrentThis = nullptr;
    // The return type of the method being generated: a primitive type, or the
    // class of the object it returns. Both are empty outside methods.
    std::optional<PrimitiveTypeAST::PrimitiveKind> CurrentReturnKind;
    const ClassInfo* CurrentReturnClass = nullptr;
    // The return type of the method being generated when it is nullable;
    // CurrentReturnKind and CurrentReturnClass are empty then.
    std::optional<ValueType> CurrentReturnNullable;
    // While field initializers run, only the fields declared before the one
    // being initialized can be read: of the static fields while static ones
    // are initialized, of the instance fields otherwise.
    size_t VisibleFieldCount = SIZE_MAX;
    bool VisibleFieldsAreStatic = false;
    // While the arguments of super(...) are generated: they can't use the
    // object, which isn't set up yet.
    bool InSuperArguments = false;

    // Helper function for logging errors
    llvm::Value* logError(const char* str);
    bool isCurrentBlockTerminated() const;
    llvm::Type* getLLVMType(const TypeAST* typeAST);
    llvm::Type* getLLVMType(PrimitiveTypeAST::PrimitiveKind kind);
    llvm::AllocaInst* createEntryBlockAlloca(llvm::Function* function, llvm::Type* type, const std::string& name);
    llvm::Value* castValueToType(llvm::Value* value, llvm::Type* targetType);
    llvm::Value* castToBoolean(llvm::Value* value);
    bool constantFitsKind(const ConstantValue& constant, PrimitiveTypeAST::PrimitiveKind kind, bool exact, std::string* whyNot);
    llvm::Value* materializeConstant(const ConstantValue& constant, PrimitiveTypeAST::PrimitiveKind kind, bool exact);
    llvm::Value* materializeConstantWithDefaultType(const ConstantValue& constant);
    PrimitiveTypeAST::PrimitiveKind defaultConstantKind(const ConstantValue& constant);
    llvm::Value* materializeConstantOperand(const ConstantValue& constant, PrimitiveTypeAST::PrimitiveKind otherKind);
    llvm::Value* codegenConstantWithDefaultType(ExprAST& expr);
    std::optional<PrimitiveTypeAST::PrimitiveKind> unifyOperandTypes(int op, llvm::Value*& left, llvm::Value*& right);
    llvm::Value* reportNoOperation(int op, PrimitiveTypeAST::PrimitiveKind left, PrimitiveTypeAST::PrimitiveKind right);
    llvm::Function* getOrCreatePanicFunction();
    void emitRuntimeCheck(llvm::Value* failed, const std::string& message);
    llvm::Value* foldIntegerArithmetic(int op, const llvm::APInt& left, const llvm::APInt& right, PrimitiveTypeAST::PrimitiveKind kind);
    llvm::Value* createCheckedIntegerArithmetic(int op, llvm::Value* left, llvm::Value* right, bool isUnsigned, unsigned bits);
    bool isBitwiseIntegerOperand(llvm::Value* value) const;
    llvm::Value* createCheckedShift(int op, llvm::Value* value, llvm::Value* amount);
    llvm::FunctionCallee getPrintfFunction();
    bool getPrintfArguments(llvm::Value* value, std::string& format, std::vector<llvm::Value*>& arguments);
    llvm::FunctionCallee getStrcmpFunction();
    llvm::StructType* getStrHeaderType();
    llvm::Value* strByteLength(llvm::IRBuilder<>& builder, llvm::Value* str);
    llvm::Value* strLength(llvm::IRBuilder<>& builder, llvm::Value* str);
    llvm::Value* strIsAscii(llvm::IRBuilder<>& builder, llvm::Value* str);
    llvm::Value* strBytes(llvm::IRBuilder<>& builder, llvm::Value* str);
    llvm::Value* createStrLiteral(const std::string& text);
    llvm::Function* getOrCreateRuntimeFunction(const std::string& name, llvm::FunctionType* type,
                                               const std::function<void(llvm::Function*, llvm::IRBuilder<>&)>& build);
    llvm::Value* emitUtf8SequenceLength(llvm::IRBuilder<>& builder, llvm::Value* lead);
    llvm::Function* getUtf8DecodeFunction();
    llvm::Function* getUtf8EncodeFunction();
    llvm::FunctionCallee getMallocFunction();
    llvm::Function* getStrMakeFunction();
    llvm::Function* getStrConcatFunction();
    llvm::Function* getStrCharAtFunction();
    std::pair<llvm::Value*, llvm::Value*> encodeChar(llvm::Value* character);
    llvm::Value* convertToStr(llvm::Value* value);
    bool codegenLoopBody(StmtAST& body, llvm::BasicBlock* breakBlock, llvm::BasicBlock* continueBlock);
    bool codegenInScope(StmtAST& statement);
    llvm::Value* codegenCountingLoop(const std::string& name,
                                     llvm::Type* variableType,
                                     PrimitiveTypeAST::PrimitiveKind variableKind,
                                     llvm::Value* start,
                                     llvm::Value* end,
                                     bool inclusive,
                                     bool isUnsigned,
                                     const std::function<llvm::Value*(llvm::Value*)>& valueAt,
                                     StmtAST& body);
    bool declareClassMembers(ClassAST& node, ClassInfo& info);
    llvm::Function* declareMethodFunction(const ClassInfo& info, const MethodImplAST& method, const std::string& functionName = "");
    bool codegenPendingBodies();
    // Generic methods: see GenericMethods.cpp.
    enum class Inference { Inferred, Unknown, Failed };
    struct InferenceArgument {
        std::unique_ptr<TypeAST> type; // null for the null literal, or a primitive of unknown kind
        bool isConstant = false; // takes the type a non-constant argument gives
        bool unknownKind = false;
    };
    Inference inferTypeArguments(const ClassInfo::Method& method, const std::vector<InferenceArgument>& arguments,
                                 std::vector<std::unique_ptr<TypeAST>>& typeArguments, bool report);
    std::unique_ptr<TypeAST> typeOfValue(const ValueType& type) const;
    std::unique_ptr<TypeAST> typeOfClass(const ClassInfo& info) const;
    const ClassInfo::Method* instantiateGenericMethod(const ClassInfo::Method& method, const std::vector<std::unique_ptr<TypeAST>>& typeArguments);
    const ClassInfo::Method* staticGenericInstance(const ClassInfo::Method& method, const std::vector<std::unique_ptr<ExprAST>>& args,
                                                   bool& unknown);
    std::optional<PrimitiveTypeAST::PrimitiveKind> staticPrimitiveKind(ExprAST& expr);
    const ClassInfo::Method* sizedMethod(const CallExprAST& call, const ClassInfo& owner);
    bool addLateClasses(std::vector<std::unique_ptr<ClassAST>>& classes);
    llvm::Function* codegenFieldInitializers(ClassAST& node, const ClassInfo& info, bool isStatic);
    bool codegenZeroFields(ClassAST& node, const ClassInfo& info);
    bool codegenApplicationEntry(const std::vector<std::unique_ptr<ClassAST>>& classes);
    llvm::Constant* getZeroValue(PrimitiveTypeAST::PrimitiveKind kind);
    const ClassInfo::Field* findField(const std::string& name) const;
    const ClassInfo::Field* findStaticField(const std::string& className, const std::string& name);
    llvm::Value* fieldPointer(const std::string& name, const ClassInfo::Field& field);
    llvm::Value* loadField(const ClassInfo& owner, llvm::Value* object, const std::string& name,
                           const ClassInfo::Field& field, bool objectAllowed = false, bool nullableAllowed = false);
    llvm::Value* loadVariable(const std::string& name, bool objectAllowed = false);
    llvm::Value* codegenCall(CallExprAST& node, bool valueUsed, bool objectAllowed = false, bool nullableAllowed = false);
    bool codegenArguments(const std::string& callee, const std::vector<std::unique_ptr<TypedIdentifierAST>>& params,
                          const std::vector<std::unique_ptr<ExprAST>>& args, std::vector<llvm::Value*>& arguments);
    llvm::Value* codegenMethodBody(MethodImplAST& node, llvm::Function* function, llvm::Function* fieldInitializer = nullptr);
    bool declareConstructor(ClassAST& node, ClassInfo& info);
    bool codegenConstructor(ClassAST& node, const ClassInfo& info, llvm::Function* fieldInitializer);
    bool codegenConstructor(ClassAST& node, const ClassInfo& info, const ClassInfo::Method& declared, llvm::Function* fieldInitializer);
    bool declareConstructor(ClassInfo& info, const MethodImplAST* constructor);
    const ClassInfo::Method* codegenConstructorArguments(const ClassInfo& info, const std::vector<std::unique_ptr<ExprAST>>& args,
                                                         std::vector<llvm::Value*>& arguments);
    std::string describeNoZeroValue(const ClassInfo::Field& field) const;
    const ClassInfo* findObjectVariable(const std::string& name) const;
    bool checkAccess(const ClassInfo& owner, Access access, const std::string& member);
    const ClassInfo::Field* findInstanceField(const ClassInfo& owner, const std::string& name);
    const ClassInfo::Field* lookupField(const ClassInfo& owner, const std::string& name) const;
    std::vector<const ClassInfo::Method*> lookupMethods(const ClassInfo& owner, const std::string& name) const;
    static bool sameParameterTypes(const std::vector<std::unique_ptr<TypedIdentifierAST>>& a,
                                   const std::vector<std::unique_ptr<TypedIdentifierAST>>& b);
    std::string typeName(const TypeAST* type);
    std::string describeSignature(const std::string& name, const ClassInfo::Method& method);
    const ClassInfo::Method* codegenOverloadArguments(const std::string& what, const std::vector<const ClassInfo::Method*>& candidates,
                                                      const std::function<std::string(const ClassInfo::Method&)>& signature,
                                                      const std::vector<std::unique_ptr<ExprAST>>& args,
                                                      std::vector<llvm::Value*>& arguments);
    bool checkConvertible(const ClassInfo& actual, const ClassInfo& expected);
    void initializeObjectHeader(const ClassInfo& info, llvm::Value* object);
    llvm::Value* loadVtable(llvm::Value* object);
    llvm::Function* getRetainFunction();
    llvm::Function* getReleaseFunction();
    llvm::FunctionCallee getFreeFunction();
    void emitRetain(llvm::Value* object);
    void emitRelease(llvm::Value* object);
    void storeObject(llvm::Value* place, llvm::Value* object);
    llvm::AllocaInst* createObjectVariable(const std::string& name);
    void releaseObjectScopes(size_t depth);
    void releaseObjectScope(const std::vector<llvm::AllocaInst*>& scope);
    bool codegenDropFunction(const ClassInfo& info);
    llvm::Value* codegenObjectOperand(ExprAST& expr, const ClassInfo& expected, bool& owned);
    void emitDestructorChain(const ClassInfo& info, llvm::Value* object);
    bool codegenDestroyFunction(const ClassInfo& info);
    // Null safety: see NullSafety.cpp.
    bool isNullLiteral(const ExprAST* expr) const;
    bool isPointerValueType(const ValueType& type) const;
    llvm::Type* getNullableLLVMType(const ValueType& type);
    std::string valueTypeName(const ValueType& type) const;
    ValueType fieldValueType(const ClassInfo::Field& field) const;
    llvm::Value* nullValue(const ValueType& type);
    llvm::Value* wrapNullable(llvm::Value* value, const ValueType& type);
    llvm::Value* isPresent(llvm::Value* nullable, const ValueType& type);
    llvm::Value* unwrapNullable(llvm::Value* nullable, const ValueType& type);
    llvm::Value* convertNullable(llvm::Value* nullable, const ValueType& from, const ValueType& to);
    std::string mayBeNull(const std::string& what) const;
    std::string cannotBeNull(ExprAST& expr, const std::string& what) const;
    std::optional<ValueType> nullableVariableType(const std::string& name) const;
    std::optional<ValueType> memberTypeOf(const ValueType& operand, ExprAST& access);
    std::optional<ValueType> nullableTypeOfExpr(ExprAST& expr, bool ignoreNarrowing = false);
    llvm::Value* codegenNullableValue(ExprAST& expr, const ValueType& type);
    llvm::Value* codegenRawNullable(ExprAST& expr, const ValueType& type);
    llvm::Value* codegenSafeNavigation(SafeNavExprAST& node, bool valueUsed);
    llvm::Value* codegenCoalesce(CoalesceExprAST& node, const ValueType* nullableResult);
    llvm::Value* codegenNullableEquality(BinaryExprAST& node);
    bool involvesNull(BinaryExprAST& node);
    void conditionNarrowing(ExprAST& condition, std::set<std::string>& whenTrue, std::set<std::string>& whenFalse);
    void narrowAfterAssignment(const std::string& name, ExprAST& value);
    static std::set<std::string> assignedVariables(const StmtAST& statement);
    static bool loopBreaksOut(const StmtAST& body);
    // Casting: see Casting.cpp.
    llvm::Function* getInstanceOfFunction();
    bool castOperandType(ExprAST& operand, const std::string& what, const ClassInfo& target, ValueType& type,
                         bool& mayBeNull, bool& downcast);
    const ClassInfo* castTargetClass(const std::string& name);
    const ClassInfo* checkTypeTest(TypeTestExprAST& node, ValueType& type);
    llvm::Value* codegenTypeTest(TypeTestExprAST& node);
    llvm::Value* codegenClassCast(CastExprAST& node);
    llvm::Value* codegenNullablePrimitiveCast(CastExprAST& node, const ValueType& type, PrimitiveTypeAST::PrimitiveKind targetKind);
    // The cycle collector: see CycleCollector.cpp.
    void buildCycleCollector();
    llvm::Function* getPossibleRootFunction();
    llvm::Function* getCollectCyclesFunction();
    uint64_t initialCycleWord(const ClassInfo& info);
    bool codegenChildrenFunction(const ClassInfo& info);
    std::vector<std::pair<std::string, const ClassInfo::Field*>> objectFieldsInReleaseOrder(const ClassInfo& info);
    llvm::Value* destructionStatePointer(const ClassInfo& info, llvm::Value* object);
    llvm::Value* codegenDestructorCall(CallExprAST& node, bool valueUsed);
    llvm::Value* codegenObjectEquality(BinaryExprAST& node, const ClassInfo* leftClass, const ClassInfo* rightClass);
    static bool isSubclassOf(const ClassInfo* subclass, const ClassInfo& superclass);
    static bool sameType(const TypeAST* a, const TypeAST* b);
    bool checkOverride(const ClassInfo& info, const MethodImplAST& method, const ClassInfo::Method& inherited);
    void createVtable(ClassInfo& info);
    std::string codeWithoutObject() const;
    bool resolveSupertypes(ClassAST& node, ClassInfo& info);
    bool declareClassAndSuperclasses(ClassInfo& info);
    bool codegenSuperConstructorCall(const ClassInfo& info, const SuperCallStmtAST* call, bool isImplicit);
    llvm::Value* instanceFieldPointer(llvm::Value* object, const std::string& name,
                                      const ClassInfo::Field& field);
    llvm::Value* codegenObjectValue(ExprAST& expr, const ClassInfo& expected);
    const ClassInfo* objectClassOf(ExprAST& expr);
    bool memberOwnerOf(ExprAST& operand, const ClassInfo*& owner, bool& isClassName);
    bool codegenMemberOwner(ExprAST& operand, const ClassInfo*& owner, llvm::Value*& object, bool& owned);
    llvm::Value* reportObjectValue(const std::string& what, const ClassInfo& objectClass);

    // Arrays: see Arrays.cpp.
    const ClassInfo* arrayClassOf(const TypeAST& elementType);
    llvm::Type* arrayElementLLVMType(const ValueType& element);
    void codegenArrayClassFunctions(ClassInfo& info);
    llvm::Value* allocateArray(const ClassInfo& array, llvm::Value* length);
    llvm::Value* codegenElementValue(ExprAST& value, const ValueType& element);
    void storeElement(llvm::Value* pointer, llvm::Value* value, const ValueType& element);
    llvm::Value* arrayElementAddress(const ClassInfo& array, llvm::Value* object, llvm::Value* index);
    llvm::Value* arrayElementPointer(const ClassInfo& array, llvm::Value* object, llvm::Value* index);
    const ClassInfo* arrayClassOfExpr(ExprAST& operand);
    llvm::Value* codegenElementPointer(ExprAST& operand, ExprAST& index, const ClassInfo& array, llvm::Value*& object, bool& owned);
    std::optional<ValueType> elementTypeOf(IndexExprAST& node);
    llvm::Value* codegenArrayNew(ArrayNewExprAST& node, const ClassInfo& array);
    llvm::Value* codegenArrayLiteral(ArrayLiteralExprAST& node, const ClassInfo& array);
    llvm::Value* codegenElement(IndexExprAST& node, const ValueType& type);
    llvm::Value* codegenArrayForEach(ForEachStmtAST& node, const ClassInfo& array);
    const ClassInfo* classOfType(const TypeAST* type) const;
    ValueType valueTypeOf(const TypeAST* type) const;
    bool checkTypeExists(const TypeAST* type, const std::string& where);
    llvm::Value* codegenNew(NewExprAST& node);
    llvm::Value* codegenWithExpectedType(ExprAST& expr, PrimitiveTypeAST::PrimitiveKind kind);
    PrimitiveTypeAST::PrimitiveKind inferPrimitiveKind(llvm::Value* value) const;
    bool isLosslessWidening(PrimitiveTypeAST::PrimitiveKind from, PrimitiveTypeAST::PrimitiveKind to) const;
    bool canCast(PrimitiveTypeAST::PrimitiveKind from, PrimitiveTypeAST::PrimitiveKind to) const;
    llvm::Value* convertImplicitly(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind targetKind);
    bool checkCastInRange(llvm::Value* failed, const std::string& description, const std::string& problem = "out of range");
    llvm::Value* createCheckedIntegerCast(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind sourceKind,
                                          PrimitiveTypeAST::PrimitiveKind targetKind, const std::string& description);
    llvm::Value* createCheckedFloatToIntegerCast(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind targetKind,
                                                 const std::string& description);
    llvm::Value* createCheckedCast(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind sourceKind,
                                   PrimitiveTypeAST::PrimitiveKind targetKind);
    llvm::Value* codegenCondition(ExprAST& condition, const char* context);
    llvm::Value* codegenShortCircuit(BinaryExprAST& node);
    llvm::Value* codegenArithmetic(int op, llvm::Value* leftValue, llvm::Value* rightValue);
    llvm::Value* codegenBitwise(int op, llvm::Value* leftValue, llvm::Value* rightValue);
    llvm::Value* codegenComparison(int op, llvm::Value* leftValue, llvm::Value* rightValue);
    llvm::Value* createExactIntegerComparison(int op, llvm::Value* left, llvm::Value* right,
                                              PrimitiveTypeAST::PrimitiveKind leftKind, PrimitiveTypeAST::PrimitiveKind rightKind);
    llvm::Value* createFloatArithmetic(int op, llvm::Value* left, llvm::Value* right);
    llvm::Value* createFloatComparison(int op, llvm::Value* left, llvm::Value* right);
    llvm::Value* createIntegerComparison(int op, llvm::Value* left, llvm::Value* right, bool isUnsigned);
    llvm::Value* createBitwiseOperation(int op, llvm::Value* left, llvm::Value* right);
    const PrimitiveTypeAST* getPrimitiveType(const TypeAST* typeAST) const;
    bool isUnsignedPrimitiveKind(PrimitiveTypeAST::PrimitiveKind kind) const;
    void setNamedPrimitiveKind(const std::string& name, PrimitiveTypeAST::PrimitiveKind kind);
    bool getNamedPrimitiveKind(const std::string& name, PrimitiveTypeAST::PrimitiveKind& outKind) const;
    void setValuePrimitiveKind(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind kind);
    bool getValuePrimitiveKind(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind& outKind) const;
    bool isUnsignedValue(llvm::Value* value) const;
    PrimitiveTypeAST::PrimitiveKind getIntegerPrimitiveKind(unsigned bitWidth, bool isUnsigned) const;
    bool isFractionalPrimitiveKind(PrimitiveTypeAST::PrimitiveKind kind) const;
    bool isFractionalValue(llvm::Value* value) const;
    unsigned getFractionalComponentBitWidth(PrimitiveTypeAST::PrimitiveKind kind) const;
    PrimitiveTypeAST::PrimitiveKind getFractionalPrimitiveKindForType(llvm::Type* type) const;
    llvm::Type* getFractionalComponentType(PrimitiveTypeAST::PrimitiveKind kind);
    llvm::StructType* getFractionalLLVMType(PrimitiveTypeAST::PrimitiveKind kind);
    llvm::Function* getOrCreateGcdFunction(unsigned bitWidth);
    llvm::Value* buildFractionValue(llvm::Value* numerator, llvm::Value* denominator, PrimitiveTypeAST::PrimitiveKind kind);
    bool decomposeFractionValue(llvm::Value* fractionValue, PrimitiveTypeAST::PrimitiveKind kind, llvm::Value*& numerator, llvm::Value*& denominator);
    llvm::Value* castIntegerToFraction(llvm::Value* value, PrimitiveTypeAST::PrimitiveKind targetKind);
    llvm::Value* castFractionToFloatingPoint(llvm::Value* value, llvm::Type* targetType);
    llvm::Value* createFractionArithmetic(int op, llvm::Value* leftValue, llvm::Value* rightValue);
    llvm::Value* createFractionComparison(int op, llvm::Value* leftValue, llvm::Value* rightValue);
};
