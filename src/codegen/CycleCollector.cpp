// The cycle collector: reclaims objects that only reference cycles keep
// alive, which reference counting alone never frees.
//
// It is the synchronous trial deletion of Bacon and Rajan ("Concurrent Cycle
// Collection in Reference Counted Systems", 2001), and runs on the program's
// own thread. A release that leaves a count above zero may have cut the last
// outside reference to a cycle, so it records the object as a possible root
// (see bp.cc.possible.root). A collection starts from those roots:
//
//  1. Mark gray: subtract the references inside the subgraph the roots reach,
//     so each object's count holds only the references from outside it.
//  2. Scan: an object with references from outside, and everything it
//     reaches, is alive (black again, with its counts restored); the rest
//     is garbage (white).
//  3. Collect: the garbage gets its counts back, plus a reference the
//     collector holds. Then all of its destructors run, while every object
//     is intact; then the garbage's fields are released, breaking its
//     cycles; then the collector lets go, which frees each object.
//
// Every object header has a word for the collector (see CycleWord): the
// object's color, whether it is in the roots buffer, and whether its class
// has no object fields, so that it can't be part of a cycle.

#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Verifier.h>

#include "CodeGenerator.hpp"

namespace {

// The bits of an object's cycle word.
enum CycleWord : uint64_t {
    ColorMask = 3,
    Black = 0,  // in use, or not looked at
    Gray = 1,   // in the subgraph being marked
    White = 2,  // garbage, until the collection that found it frees it
    Purple = 3, // a possible root
    Buffered = 4, // in the roots buffer, which frees it if it dies there
    Acyclic = 8,  // of a class without object fields
};

// A collection starts when this many possible roots are recorded.
constexpr uint64_t RootsThreshold = 10000;

} // namespace

// The collector's runtime, built when first needed: bp.cc.possible.root
// (which bp.release calls) and bp.cc.collect (which System.collectCycles()
// and the end of the program call), and the functions they use.
void CodeGenerator::buildCycleCollector() {
    llvm::Type* ptr = Builder.getPtrTy();
    llvm::Type* i64 = Builder.getInt64Ty();
    llvm::Type* voidType = Builder.getVoidTy();
    llvm::StructType* header = Classes.at("Object").type;
    auto* unary = llvm::FunctionType::get(voidType, {ptr}, false);
    auto* nullary = llvm::FunctionType::get(voidType, false);

    // A growable list of objects: {ptr data, i64 size, i64 capacity}.
    llvm::StructType* listType = llvm::StructType::create(TheContext, {ptr, i64, i64}, "bp.cc.list");
    auto makeList = [&](const std::string& name) {
        return new llvm::GlobalVariable(*TheModule, listType, false, llvm::GlobalValue::InternalLinkage,
                                        llvm::Constant::getNullValue(listType), name);
    };
    llvm::GlobalVariable* roots = makeList("bp.cc.roots");     // the possible roots
    llvm::GlobalVariable* stack = makeList("bp.cc.stack");     // the objects a traversal has yet to visit
    llvm::GlobalVariable* garbage = makeList("bp.cc.garbage"); // the garbage a collection found
    auto* running = new llvm::GlobalVariable(*TheModule, Builder.getInt1Ty(), false, llvm::GlobalValue::InternalLinkage,
                                             Builder.getFalse(), "bp.cc.running");

    auto create = [&](llvm::FunctionType* type, const std::string& name) {
        return llvm::Function::Create(type, llvm::Function::InternalLinkage, name, TheModule.get());
    };
    llvm::Function* append = create(llvm::FunctionType::get(voidType, {ptr, ptr}, false), "bp.cc.append");
    llvm::Function* push = create(unary, "bp.cc.push");
    llvm::Function* possibleRoot = create(unary, "bp.cc.possible.root");
    llvm::Function* markGray = create(unary, "bp.cc.mark.gray");
    llvm::Function* scanBlack = create(unary, "bp.cc.scan.black");
    llvm::Function* scan = create(unary, "bp.cc.scan");
    llvm::Function* collectWhite = create(unary, "bp.cc.collect.white");
    llvm::Function* collect = create(nullary, "bp.cc.collect");

    // Header access for the functions below, each built with its own builder.
    auto countPointer = [&](llvm::IRBuilder<>& b, llvm::Value* object) { return b.CreateStructGEP(header, object, 1, "count.ptr"); };
    auto wordPointer = [&](llvm::IRBuilder<>& b, llvm::Value* object) { return b.CreateStructGEP(header, object, 2, "cycle.ptr"); };
    auto loadCount = [&](llvm::IRBuilder<>& b, llvm::Value* object) { return b.CreateLoad(i64, countPointer(b, object), "count"); };
    auto addToCount = [&](llvm::IRBuilder<>& b, llvm::Value* object, int64_t delta) {
        llvm::Value* pointer = countPointer(b, object);
        b.CreateStore(b.CreateAdd(b.CreateLoad(i64, pointer), b.getInt64(delta)), pointer);
    };
    auto loadWord = [&](llvm::IRBuilder<>& b, llvm::Value* object) { return b.CreateLoad(i64, wordPointer(b, object), "cycle"); };
    auto colorOf = [&](llvm::IRBuilder<>& b, llvm::Value* word) { return b.CreateAnd(word, b.getInt64(ColorMask), "color"); };
    auto hasColor = [&](llvm::IRBuilder<>& b, llvm::Value* object, CycleWord color) {
        return b.CreateICmpEQ(colorOf(b, loadWord(b, object)), b.getInt64(color));
    };
    auto setColor = [&](llvm::IRBuilder<>& b, llvm::Value* object, CycleWord color) {
        llvm::Value* pointer = wordPointer(b, object);
        llvm::Value* word = b.CreateAnd(b.CreateLoad(i64, pointer), b.getInt64(~static_cast<uint64_t>(ColorMask)));
        b.CreateStore(b.CreateOr(word, b.getInt64(color)), pointer);
    };
    auto clearBuffered = [&](llvm::IRBuilder<>& b, llvm::Value* object) {
        llvm::Value* pointer = wordPointer(b, object);
        b.CreateStore(b.CreateAnd(b.CreateLoad(i64, pointer), b.getInt64(~static_cast<uint64_t>(Buffered))), pointer);
    };
    auto callSlot = [&](llvm::IRBuilder<>& b, llvm::Value* object, unsigned slot) {
        llvm::Value* vtable = b.CreateLoad(ptr, b.CreateStructGEP(header, object, 0, "vtable.ptr"), "vtable");
        b.CreateCall(unary, b.CreateLoad(ptr, b.CreateConstInBoundsGEP1_32(ptr, vtable, slot)), {object});
    };
    // Pushes the objects in `object`'s fields onto the stack.
    auto pushChildren = [&](llvm::IRBuilder<>& b, llvm::Value* object) { callSlot(b, object, ChildrenSlot); };
    auto listField = [&](llvm::IRBuilder<>& b, llvm::GlobalVariable* list, unsigned field) {
        return b.CreateStructGEP(listType, list, field);
    };
    auto stackSize = [&](llvm::IRBuilder<>& b) { return b.CreateLoad(i64, listField(b, stack, 1), "stack.size"); };
    auto ifThen = [&](llvm::IRBuilder<>& b, llvm::Value* condition, const std::function<void()>& then) {
        llvm::Function* function = b.GetInsertBlock()->getParent();
        llvm::BasicBlock* thenBlock = llvm::BasicBlock::Create(TheContext, "then", function);
        llvm::BasicBlock* endBlock = llvm::BasicBlock::Create(TheContext, "endif", function);
        b.CreateCondBr(condition, thenBlock, endBlock);
        b.SetInsertPoint(thenBlock);
        then();
        b.CreateBr(endBlock);
        b.SetInsertPoint(endBlock);
    };
    // Pops objects off the stack until it is back to `base` objects, running
    // `visit` on each; `visit` may push more.
    auto drain = [&](llvm::IRBuilder<>& b, llvm::Value* base, const std::function<void(llvm::Value*)>& visit) {
        llvm::Function* function = b.GetInsertBlock()->getParent();
        llvm::BasicBlock* conditionBlock = llvm::BasicBlock::Create(TheContext, "drain.cond", function);
        llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(TheContext, "drain.body", function);
        llvm::BasicBlock* endBlock = llvm::BasicBlock::Create(TheContext, "drain.end", function);
        b.CreateBr(conditionBlock);
        b.SetInsertPoint(conditionBlock);
        llvm::Value* size = stackSize(b);
        b.CreateCondBr(b.CreateICmpUGT(size, base), bodyBlock, endBlock);
        b.SetInsertPoint(bodyBlock);
        llvm::Value* top = b.CreateSub(size, b.getInt64(1));
        b.CreateStore(top, listField(b, stack, 1));
        llvm::Value* data = b.CreateLoad(ptr, listField(b, stack, 0));
        visit(b.CreateLoad(ptr, b.CreateGEP(ptr, data, top), "object"));
        b.CreateBr(conditionBlock);
        b.SetInsertPoint(endBlock);
    };
    // Runs `body` on each object of `list`, in order. The list must not grow
    // meanwhile.
    auto forEach = [&](llvm::IRBuilder<>& b, llvm::GlobalVariable* list, const std::function<void(llvm::Value*)>& body) {
        llvm::Function* function = b.GetInsertBlock()->getParent();
        llvm::BasicBlock* before = b.GetInsertBlock();
        llvm::BasicBlock* conditionBlock = llvm::BasicBlock::Create(TheContext, "each.cond", function);
        llvm::BasicBlock* bodyBlock = llvm::BasicBlock::Create(TheContext, "each.body", function);
        llvm::BasicBlock* endBlock = llvm::BasicBlock::Create(TheContext, "each.end", function);
        llvm::Value* size = b.CreateLoad(i64, listField(b, list, 1), "size");
        b.CreateBr(conditionBlock);
        b.SetInsertPoint(conditionBlock);
        llvm::PHINode* index = b.CreatePHI(i64, 2, "i");
        index->addIncoming(b.getInt64(0), before);
        b.CreateCondBr(b.CreateICmpULT(index, size), bodyBlock, endBlock);
        b.SetInsertPoint(bodyBlock);
        llvm::Value* data = b.CreateLoad(ptr, listField(b, list, 0));
        body(b.CreateLoad(ptr, b.CreateGEP(ptr, data, index), "object"));
        index->addIncoming(b.CreateAdd(index, b.getInt64(1)), b.GetInsertBlock());
        b.CreateBr(conditionBlock);
        b.SetInsertPoint(endBlock);
    };
    auto build = [&](llvm::Function* function, const std::function<void(llvm::IRBuilder<>&)>& body) {
        llvm::IRBuilder<> b(llvm::BasicBlock::Create(TheContext, "entry", function));
        body(b);
        b.CreateRetVoid();
    };

    // void bp.cc.append(ptr list, ptr object)
    build(append, [&](llvm::IRBuilder<>& b) {
        llvm::Value* list = append->getArg(0);
        llvm::Value* sizePointer = b.CreateStructGEP(listType, list, 1);
        llvm::Value* capacityPointer = b.CreateStructGEP(listType, list, 2);
        llvm::Value* dataPointer = b.CreateStructGEP(listType, list, 0);
        llvm::Value* size = b.CreateLoad(i64, sizePointer, "size");
        ifThen(b, b.CreateICmpEQ(size, b.CreateLoad(i64, capacityPointer)), [&]() {
            llvm::Value* capacity = b.CreateLoad(i64, capacityPointer);
            llvm::Value* grown = b.CreateSelect(b.CreateICmpEQ(capacity, b.getInt64(0)), b.getInt64(64),
                                                b.CreateMul(capacity, b.getInt64(2)), "capacity");
            llvm::FunctionCallee realloc = TheModule->getOrInsertFunction("realloc", llvm::FunctionType::get(ptr, {ptr, i64}, false));
            llvm::Value* data = b.CreateCall(realloc, {b.CreateLoad(ptr, dataPointer), b.CreateMul(grown, b.getInt64(8))}, "data");
            llvm::Function* panic = getOrCreatePanicFunction();
            ifThen(b, b.CreateIsNull(data), [&]() {
                b.CreateCall(panic, {b.CreateGlobalString("Out of memory for the cycle collector", "cc.oom")});
            });
            b.CreateStore(data, dataPointer);
            b.CreateStore(grown, capacityPointer);
        });
        b.CreateStore(append->getArg(1), b.CreateGEP(ptr, b.CreateLoad(ptr, dataPointer), size));
        b.CreateStore(b.CreateAdd(size, b.getInt64(1)), sizePointer);
    });

    // void bp.cc.push(ptr object): onto the stack, unless null. The
    // <children> functions call it for each object field.
    build(push, [&](llvm::IRBuilder<>& b) {
        ifThen(b, b.CreateIsNotNull(push->getArg(0)), [&]() { b.CreateCall(append, {stack, push->getArg(0)}); });
    });

    // void bp.cc.possible.root(ptr object): after a release that left the
    // count above zero. Not for an object that is a root already, nor one of
    // the garbage the running collection frees.
    build(possibleRoot, [&](llvm::IRBuilder<>& b) {
        llvm::Value* object = possibleRoot->getArg(0);
        llvm::Value* word = loadWord(b, object);
        llvm::Value* color = colorOf(b, word);
        llvm::Value* skip = b.CreateOr(b.CreateICmpNE(b.CreateAnd(word, b.getInt64(Acyclic)), b.getInt64(0)),
                                       b.CreateOr(b.CreateICmpEQ(color, b.getInt64(Purple)), b.CreateICmpEQ(color, b.getInt64(White))));
        llvm::BasicBlock* recordBlock = llvm::BasicBlock::Create(TheContext, "record", possibleRoot);
        llvm::BasicBlock* doneBlock = llvm::BasicBlock::Create(TheContext, "done", possibleRoot);
        b.CreateCondBr(skip, doneBlock, recordBlock);
        b.SetInsertPoint(recordBlock);
        llvm::Value* purple = b.CreateOr(b.CreateAnd(word, b.getInt64(~static_cast<uint64_t>(ColorMask))), b.getInt64(Purple));
        b.CreateStore(b.CreateOr(purple, b.getInt64(Buffered)), wordPointer(b, object));
        ifThen(b, b.CreateICmpEQ(b.CreateAnd(word, b.getInt64(Buffered)), b.getInt64(0)),
               [&]() { b.CreateCall(append, {roots, object}); });
        llvm::Value* full = b.CreateICmpUGE(b.CreateLoad(i64, listField(b, roots, 1)), b.getInt64(RootsThreshold));
        ifThen(b, full, [&]() { b.CreateCall(collect); });
        b.CreateBr(doneBlock);
        b.SetInsertPoint(doneBlock);
    });

    // void bp.cc.mark.gray(ptr object): subtracts the references inside the
    // subgraph `object` reaches.
    build(markGray, [&](llvm::IRBuilder<>& b) {
        llvm::Value* object = markGray->getArg(0);
        ifThen(b, b.CreateNot(hasColor(b, object, Gray)), [&]() {
            setColor(b, object, Gray);
            llvm::Value* base = stackSize(b);
            pushChildren(b, object);
            drain(b, base, [&](llvm::Value* child) {
                addToCount(b, child, -1);
                ifThen(b, b.CreateNot(hasColor(b, child, Gray)), [&]() {
                    setColor(b, child, Gray);
                    pushChildren(b, child);
                });
            });
        });
    });

    // void bp.cc.scan.black(ptr object): `object` is alive, so is everything
    // it reaches: their counts get back the references mark gray took.
    build(scanBlack, [&](llvm::IRBuilder<>& b) {
        llvm::Value* object = scanBlack->getArg(0);
        setColor(b, object, Black);
        llvm::Value* base = stackSize(b);
        pushChildren(b, object);
        drain(b, base, [&](llvm::Value* child) {
            addToCount(b, child, 1);
            ifThen(b, b.CreateNot(hasColor(b, child, Black)), [&]() {
                setColor(b, child, Black);
                pushChildren(b, child);
            });
        });
    });

    // void bp.cc.scan(ptr object): a gray object that still has references
    // from outside is alive; one without is garbage, unless scan black
    // finds it alive later.
    build(scan, [&](llvm::IRBuilder<>& b) {
        llvm::Value* base = stackSize(b);
        b.CreateCall(append, {stack, scan->getArg(0)});
        drain(b, base, [&](llvm::Value* object) {
            ifThen(b, hasColor(b, object, Gray), [&]() {
                llvm::BasicBlock* aliveBlock = llvm::BasicBlock::Create(TheContext, "alive", scan);
                llvm::BasicBlock* whiteBlock = llvm::BasicBlock::Create(TheContext, "white", scan);
                llvm::BasicBlock* nextBlock = llvm::BasicBlock::Create(TheContext, "next", scan);
                b.CreateCondBr(b.CreateICmpSGT(loadCount(b, object), b.getInt64(0)), aliveBlock, whiteBlock);
                b.SetInsertPoint(aliveBlock);
                b.CreateCall(scanBlack, {object});
                b.CreateBr(nextBlock);
                b.SetInsertPoint(whiteBlock);
                setColor(b, object, White);
                pushChildren(b, object);
                b.CreateBr(nextBlock);
                b.SetInsertPoint(nextBlock);
            });
        });
    });

    // void bp.cc.collect.white(ptr object): adds the garbage `object`
    // reaches to the garbage list. A root that is still buffered is left for
    // its own turn.
    build(collectWhite, [&](llvm::IRBuilder<>& b) {
        llvm::Value* base = stackSize(b);
        b.CreateCall(append, {stack, collectWhite->getArg(0)});
        drain(b, base, [&](llvm::Value* object) {
            llvm::Value* word = loadWord(b, object);
            llvm::Value* isGarbage = b.CreateAnd(b.CreateICmpEQ(colorOf(b, word), b.getInt64(White)),
                                                 b.CreateICmpEQ(b.CreateAnd(word, b.getInt64(Buffered)), b.getInt64(0)));
            ifThen(b, isGarbage, [&]() {
                setColor(b, object, Black);
                b.CreateCall(append, {garbage, object});
                pushChildren(b, object);
            });
        });
    });

    // void bp.cc.collect(): a collection, unless one is running (a
    // destructor of the garbage may cause another).
    build(collect, [&](llvm::IRBuilder<>& b) {
        llvm::BasicBlock* runBlock = llvm::BasicBlock::Create(TheContext, "run", collect);
        llvm::BasicBlock* doneBlock = llvm::BasicBlock::Create(TheContext, "done", collect);
        b.CreateCondBr(b.CreateLoad(b.getInt1Ty(), running), doneBlock, runBlock);
        b.SetInsertPoint(runBlock);
        b.CreateStore(b.getTrue(), running);

        // Mark the roots that are still purple and alive gray, keeping them
        // in the buffer. The others leave it; one that died there (black,
        // with a count of 0: see bp.release) is freed now.
        llvm::Value* kept = b.CreateAlloca(i64, nullptr, "kept");
        b.CreateStore(b.getInt64(0), kept);
        forEach(b, roots, [&](llvm::Value* root) {
            llvm::Value* word = loadWord(b, root);
            llvm::Value* count = loadCount(b, root);
            llvm::Value* candidate = b.CreateAnd(b.CreateICmpEQ(colorOf(b, word), b.getInt64(Purple)),
                                                 b.CreateICmpSGT(count, b.getInt64(0)));
            llvm::BasicBlock* markBlock = llvm::BasicBlock::Create(TheContext, "mark", collect);
            llvm::BasicBlock* removeBlock = llvm::BasicBlock::Create(TheContext, "remove", collect);
            llvm::BasicBlock* nextBlock = llvm::BasicBlock::Create(TheContext, "next", collect);
            b.CreateCondBr(candidate, markBlock, removeBlock);
            b.SetInsertPoint(markBlock);
            b.CreateCall(markGray, {root});
            llvm::Value* index = b.CreateLoad(i64, kept);
            b.CreateStore(root, b.CreateGEP(ptr, b.CreateLoad(ptr, listField(b, roots, 0)), index));
            b.CreateStore(b.CreateAdd(index, b.getInt64(1)), kept);
            b.CreateBr(nextBlock);
            b.SetInsertPoint(removeBlock);
            clearBuffered(b, root);
            llvm::Value* died = b.CreateAnd(b.CreateICmpEQ(colorOf(b, word), b.getInt64(Black)),
                                            b.CreateICmpEQ(count, b.getInt64(0)));
            ifThen(b, died, [&]() { b.CreateCall(getFreeFunction(), {root}); });
            b.CreateBr(nextBlock);
            b.SetInsertPoint(nextBlock);
        });
        b.CreateStore(b.CreateLoad(i64, kept), listField(b, roots, 1));

        forEach(b, roots, [&](llvm::Value* root) { b.CreateCall(scan, {root}); });
        forEach(b, roots, [&](llvm::Value* root) {
            clearBuffered(b, root);
            b.CreateCall(collectWhite, {root});
        });
        b.CreateStore(b.getInt64(0), listField(b, roots, 1));

        // The garbage gets back the references mark gray took, and one for
        // the collector, so that none of it goes while its destructors run.
        // It is white again, so that releasing its fields doesn't make it a
        // possible root.
        forEach(b, garbage, [&](llvm::Value* object) {
            llvm::Value* base = stackSize(b);
            pushChildren(b, object);
            drain(b, base, [&](llvm::Value* child) { addToCount(b, child, 1); });
            addToCount(b, object, 1);
            setColor(b, object, White);
        });
        // All the destructors run before any field goes (see
        // codegenDestroyFunction), then the drop functions release the
        // fields and clear them (see codegenDropFunction).
        forEach(b, garbage, [&](llvm::Value* object) { callSlot(b, object, DestroySlot); });
        forEach(b, garbage, [&](llvm::Value* object) { callSlot(b, object, DropSlot); });
        // Only the collector's reference is left, unless a destructor kept
        // one; letting go frees the object.
        forEach(b, garbage, [&](llvm::Value* object) {
            ifThen(b, b.CreateICmpNE(loadCount(b, object), b.getInt64(1)), [&]() {
                b.CreateCall(getOrCreatePanicFunction(),
                             {b.CreateGlobalString("A destructor kept a reference to its object, which outlives it", "cc.kept")});
            });
            b.CreateCall(getReleaseFunction(), {object});
        });
        b.CreateStore(b.getInt64(0), listField(b, garbage, 1));
        // The stack and the garbage list are empty again, and so is the roots
        // buffer unless the destructors released objects: an empty list
        // gives its memory back.
        for (llvm::GlobalVariable* list : {garbage, stack, roots}) {
            ifThen(b, b.CreateICmpEQ(b.CreateLoad(i64, listField(b, list, 1)), b.getInt64(0)), [&]() {
                b.CreateCall(getFreeFunction(), {b.CreateLoad(ptr, listField(b, list, 0))});
                b.CreateStore(llvm::Constant::getNullValue(listType), list);
            });
        }

        b.CreateStore(b.getFalse(), running);
        b.CreateBr(doneBlock);
        b.SetInsertPoint(doneBlock);
    });
}

llvm::Function* CodeGenerator::getPossibleRootFunction() {
    if (!TheModule->getFunction("bp.cc.possible.root")) {
        buildCycleCollector();
    }
    return TheModule->getFunction("bp.cc.possible.root");
}

llvm::Function* CodeGenerator::getCollectCyclesFunction() {
    if (!TheModule->getFunction("bp.cc.collect")) {
        buildCycleCollector();
    }
    return TheModule->getFunction("bp.cc.collect");
}

// The initial cycle word of an object of class `info`.
uint64_t CodeGenerator::initialCycleWord(const ClassInfo& info) {
    const bool holdsObjects = info.isArray() ? info.element->objectClass != nullptr : !objectFieldsInReleaseOrder(info).empty();
    return holdsObjects ? Black : Acyclic;
}

// `Name.<children>(this)`, in its vtable slot: pushes the objects in the
// object's fields onto the collector's stack.
bool CodeGenerator::codegenChildrenFunction(const ClassInfo& info) {
    llvm::Function* function = info.children;
    llvm::Value* object = function->getArg(0);
    object->setName("this");
    const auto fields = objectFieldsInReleaseOrder(info);
    llvm::Function* push = fields.empty() ? nullptr : (getPossibleRootFunction(), TheModule->getFunction("bp.cc.push"));
    Builder.SetInsertPoint(llvm::BasicBlock::Create(TheContext, "entry", function));
    if (push) {
        for (const auto& [name, field] : fields) {
            llvm::Value* pointer = instanceFieldPointer(object, field->owner->name + "." + name, *field);
            Builder.CreateCall(push, {Builder.CreateLoad(Builder.getPtrTy(), pointer, name + ".val")});
        }
    }
    Builder.CreateRetVoid();
    return !llvm::verifyFunction(*function, &llvm::errs());
}
