#include <map>
#include <iostream>

#include "parser.hpp"
#include "../lexer/tokens.hpp"

std::unique_ptr<StmtAST> Parser::parseStatement() {
    Parser::logln("Parsing Statement...");

    int16_t currentToken = lexer.getCurrentToken();

    if (currentToken == '{') {
        lexer.getNextToken();
        std::vector<std::unique_ptr<StmtAST>> statements;
        while (lexer.getCurrentToken() != '}') {
            auto nestedStatement = parseStatement();
            if (!nestedStatement) {
                return nullptr;
            }
            statements.push_back(std::move(nestedStatement));
        }

        lexer.getNextToken();
        return std::make_unique<BlockStmtAST>(std::move(statements));
    }

    if (currentToken == tok_if) {
        if (lexer.getNextToken() != '(') {
            std::cerr << "Error: Expected '(' after if." << std::endl;
            return nullptr;
        }

        lexer.getNextToken();
        auto condition = parseExpression();
        if (!condition) {
            return nullptr;
        }

        if (lexer.getCurrentToken() != ')') {
            std::cerr << "Error: Expected ')' after if condition." << std::endl;
            return nullptr;
        }

        lexer.getNextToken();
        auto thenStatement = parseStatement();
        if (!thenStatement) {
            return nullptr;
        }

        std::unique_ptr<StmtAST> elseStatement = nullptr;
        if (lexer.getCurrentToken() == tok_else) {
            lexer.getNextToken();
            elseStatement = parseStatement();
            if (!elseStatement) {
                return nullptr;
            }
        }

        return std::make_unique<IfStmtAST>(std::move(condition), std::move(thenStatement), std::move(elseStatement));
    }

    if (currentToken == tok_while) {
        if (lexer.getNextToken() != '(') {
            std::cerr << "Error: Expected '(' after while." << std::endl;
            return nullptr;
        }

        lexer.getNextToken();
        auto condition = parseExpression();
        if (!condition) {
            return nullptr;
        }

        if (lexer.getCurrentToken() != ')') {
            std::cerr << "Error: Expected ')' after while condition." << std::endl;
            return nullptr;
        }

        lexer.getNextToken();
        auto body = parseStatement();
        if (!body) {
            return nullptr;
        }

        return std::make_unique<WhileStmtAST>(std::move(condition), std::move(body));
    }

    if (currentToken == tok_do) {
        return parseDoWhileStatement();
    }

    if (currentToken == tok_for) {
        return parseForStatement();
    }

    if (currentToken == tok_switch) {
        return parseSwitchStatement();
    }

    if (currentToken == tok_break || currentToken == tok_continue) {
        const bool isBreak = currentToken == tok_break;
        if (lexer.getNextToken() != ';') {
            std::cerr << "Error: Expected ';' after " << (isBreak ? "break" : "continue") << "." << std::endl;
            return nullptr;
        }
        lexer.getNextToken();
        if (isBreak) {
            return std::make_unique<BreakStmtAST>();
        }
        return std::make_unique<ContinueStmtAST>();
    }

    if (currentToken == tok_return) {
        return parseReturnStatement();
    }

    if (TokenUtils::isPrimitiveTypeToken(currentToken)) {
        auto variableType = parseVariableType();
        if (!variableType) {
            return nullptr;
        }

        if (lexer.getCurrentToken() != tok_identifier) {
            std::cerr << "Error: Expected variable name identifier." << std::endl;
            return nullptr;
        }

        const std::string variableName = lexer.getIdentifierName();
        lexer.getNextToken();
        return parseVariableDeclarationRest(std::move(variableType), variableName);
    }

    if (currentToken == tok_identifier
        && (lexer.getIdentifierName() == "DefaultLogger" || lexer.getIdentifierName() == "Defaultlogger")) {
        return parseLoggerCall();
    }

    if (currentToken == tok_identifier) {
        const std::string name = lexer.getIdentifierName();
        std::unique_ptr<TypeAST> classType;
        if (!parseClassDeclarationType(name, classType)) {
            return nullptr;
        }
        if (classType) {
            const std::string variableName = lexer.getIdentifierName();
            lexer.getNextToken();
            return parseVariableDeclarationRest(std::move(classType), variableName);
        }
        return parseSimpleStatementEnd(parsePostfixExpression(parseIdentifierRest(name)));
    }

    if (currentToken == tok_this || currentToken == tok_new) {
        return parseSimpleStatementEnd(parsePostfixExpression(parsePrimaryExpression()));
    }

    // super(args); or super.method(args)...;
    if (currentToken == tok_super) {
        if (lexer.getNextToken() != '(') {
            return parseSimpleStatementEnd(parsePostfixExpression(parseSuperRest()));
        }
        std::vector<std::unique_ptr<ExprAST>> args;
        if (!parseArguments("super", args)) {
            return nullptr;
        }
        if (lexer.getCurrentToken() != ';') {
            std::cerr << "Error: Expected ';' after super(...)." << std::endl;
            return nullptr;
        }
        lexer.getNextToken();
        return std::make_unique<SuperCallStmtAST>(std::move(args));
    }

    std::cerr << "Error: Unknown statement starting token." << std::endl;
    return nullptr;
}

// After the identifier `name` at the start of a statement: if a variable
// name follows, as in `ClassName name` and `ClassName? name`, sets `type` to
// that class type and stops at the variable name. Otherwise leaves `type`
// empty and stops at the token after `name`. False on a syntax error.
bool Parser::parseClassDeclarationType(const std::string& name, std::unique_ptr<TypeAST>& type) {
    // No statement starts with a comparison, so a '<' starts type arguments;
    // `name[]` starts an array type, and `name[i]` an element.
    const int16_t next = lexer.getNextToken();
    if (next != '?' && next != tok_identifier && next != '<' && !(next == '[' && arrayTypeFollows())) {
        return true;
    }
    auto classType = parseClassTypeRest(name);
    if (!classType || !(classType = parseTypeSuffixes(std::move(classType)))) {
        return false;
    }
    if (lexer.getCurrentToken() != tok_identifier) {
        std::cerr << "Error: Expected a variable name after '" << spellType(*classType) << "'." << std::endl;
        return false;
    }
    type = std::move(classType);
    return true;
}

// The class type named `name`, with the current token after the name: with
// type arguments, `Name<T, U>`, an instance of a generic class, recorded to
// be parsed later (see instantiateGenericClasses). In a generic class, the
// name of a type parameter gives the type it stands for. Stops at the token
// after the type. Null on a syntax error.
std::unique_ptr<TypeAST> Parser::parseClassTypeRest(const std::string& name) {
    if (const auto parameter = typeArguments.find(name); parameter != typeArguments.end()) {
        if (lexer.getCurrentToken() == '<') {
            std::cerr << "Error: Type parameter '" << name << "' can't have type arguments." << std::endl;
            return nullptr;
        }
        return cloneType(*parameter->second);
    }
    if (lexer.getCurrentToken() != '<') {
        if (recordInstances) {
            plainClassNames.insert(name);
        }
        return std::make_unique<ClassTypeAST>(name);
    }

    std::vector<std::unique_ptr<TypeAST>> arguments;
    do {
        const int16_t token = lexer.getNextToken(); // move past '<' or ','
        if ((!TokenUtils::isPrimitiveTypeToken(token) || token == tok_void) && token != tok_identifier) {
            std::cerr << "Error: Expected a type argument of class '" << name << "'." << std::endl;
            return nullptr;
        }
        auto argument = parseVariableType();
        if (!argument) {
            return nullptr;
        }
        arguments.push_back(std::move(argument));
    } while (lexer.getCurrentToken() == ',');
    if (lexer.getCurrentToken() == tok_shift_right) {
        lexer.splitShiftRight(); // `Box<Box<i32>>`: the first '>' closes this list, the second the enclosing one
    } else if (lexer.getCurrentToken() == '>') {
        lexer.getNextToken();
    } else {
        std::cerr << "Error: Expected ',' or '>' after a type argument of class '" << name << "'." << std::endl;
        return nullptr;
    }

    std::string instanceName = name + "<";
    for (size_t i = 0; i < arguments.size(); ++i) {
        instanceName += (i ? ", " : "") + spellType(*arguments[i]);
    }
    instanceName += ">";
    auto type = std::make_unique<ClassTypeAST>(instanceName, name, std::move(arguments));
    if (recordInstances && genericInstanceNames.insert(instanceName).second) {
        genericInstances.push_back({instanceName, name, cloneType(*type)});
    }
    return type;
}

// Parses a variable type `T`, `T?` or `T[]`, starting at the primitive type
// token, or a class type `ClassName`, `ClassName<T, U>`, or either with '?'.
// Stops at the token after the type.
std::unique_ptr<TypeAST> Parser::parseVariableType() {
    std::unique_ptr<TypeAST> elementType;
    if (lexer.getCurrentToken() == tok_identifier) {
        const std::string name = lexer.getIdentifierName();
        lexer.getNextToken();
        elementType = parseClassTypeRest(name);
        if (!elementType) {
            return nullptr;
        }
    } else {
        elementType = ParserUtils::getPrimitiveTypeFromToken(lexer.getCurrentToken());
        if (!elementType) {
            std::cerr << "Error: Expected a type." << std::endl;
            return nullptr;
        }
        lexer.getNextToken();
    }

    return parseTypeSuffixes(std::move(elementType));
}

// The '?' and '[]' that follow the type `type`, in any number and order:
// `T?[]` is an array of nullable values, `T[]?` a nullable array, `T[][]` an
// array of arrays. Stops at the token after them.
std::unique_ptr<TypeAST> Parser::parseTypeSuffixes(std::unique_ptr<TypeAST> type) {
    while (lexer.getCurrentToken() == '?' || lexer.getCurrentToken() == '[') {
        const auto* primitive = dynamic_cast<const PrimitiveTypeAST*>(type.get());
        if (primitive && primitive->getKind() == PrimitiveTypeAST::VOID) {
            std::cerr << "Error: void has no values, so it can't be nullable or an array element." << std::endl;
            return nullptr;
        }
        if (lexer.getCurrentToken() == '?') {
            type = ParserUtils::makeNullable(std::move(type));
            lexer.getNextToken();
            continue;
        }
        if (lexer.getNextToken() != ']') {
            std::cerr << "Error: Expected ']' to close an array type." << std::endl;
            return nullptr;
        }
        lexer.getNextToken();
        type = std::make_unique<ArrayTypeAST>(std::move(type));
    }
    return type;
}

// Whether the current '[' starts the '[]' of an array type, rather than an
// index. Stays at the '['.
bool Parser::arrayTypeFollows() {
    const Lexer::Position start = lexer.mark();
    const bool follows = lexer.getNextToken() == ']';
    lexer.reset(start);
    return follows;
}

// Parses `= value;` after `T name`, consuming the ';'.
std::unique_ptr<StmtAST> Parser::parseVariableDeclarationRest(std::unique_ptr<TypeAST> type, const std::string &name) {
    if (lexer.getCurrentToken() != '=') {
        std::cerr << "Error: Expected '=' after variable name." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    auto initializer = parseExpression();
    if (!initializer) {
        return nullptr;
    }

    if (lexer.getCurrentToken() != ';') {
        std::cerr << "Error: Expected ';' after variable declaration." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    return std::make_unique<VarDeclStmtAST>(std::move(type), name, std::move(initializer));
}

// Parses the rest of a loop after `for (T name :`: either a range loop
// `start..end) body` / `start..=end) body`, or a for-each loop `xs) body`.
std::unique_ptr<StmtAST> Parser::parseForColonRest(std::unique_ptr<TypeAST> type, const std::string &name) {
    auto start = parseRangeBound();
    if (!start) {
        return nullptr;
    }

    const int16_t rangeToken = lexer.getCurrentToken();
    if (rangeToken == ')') {
        lexer.getNextToken();
        auto body = parseStatement();
        if (!body) {
            return nullptr;
        }
        return std::make_unique<ForEachStmtAST>(std::move(type), name, std::move(start), std::move(body));
    }

    if (rangeToken != tok_range && rangeToken != tok_range_inclusive) {
        std::cerr << "Error: Expected ')', '..' or '..=' in for loop over '" << name << "'." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    auto end = parseRangeBound();
    if (!end) {
        return nullptr;
    }

    if (lexer.getCurrentToken() != ')') {
        std::cerr << "Error: Expected ')' after range in for loop." << std::endl;
        return nullptr;
    }
    lexer.getNextToken();

    auto body = parseStatement();
    if (!body) {
        return nullptr;
    }

    return std::make_unique<RangeForStmtAST>(std::move(type), name, std::move(start), std::move(end),
                                             rangeToken == tok_range_inclusive, std::move(body));
}

// Ends an assignment or call statement whose start (the target, or the
// call) has been parsed as `expr`: the `= value` of an assignment, then the
// ';'. Moves past the ';'.
std::unique_ptr<StmtAST> Parser::parseSimpleStatementEnd(std::unique_ptr<ExprAST> expr) {
    auto statement = parseSimpleStatementRest(std::move(expr));
    if (!statement) {
        return nullptr;
    }
    if (lexer.getCurrentToken() != ';') {
        std::cerr << "Error: Expected ';' after statement." << std::endl;
        return nullptr;
    }
    lexer.getNextToken();
    return statement;
}

// Parses an assignment or call statement without its ';' (also a for-loop
// initializer or update), starting at its first token. Stops at the token
// after it: the caller checks for ';' or ')'.
std::unique_ptr<StmtAST> Parser::parseSimpleStatement() {
    const int16_t currentToken = lexer.getCurrentToken();
    if (currentToken != tok_identifier && currentToken != tok_this && currentToken != tok_new) {
        std::cerr << "Error: Expected an assignment or a call." << std::endl;
        return nullptr;
    }
    return parseSimpleStatementRest(parsePostfixExpression(parsePrimaryExpression()));
}

// Turns `expr`, parsed from the start of a statement, into a statement: with
// `= value` after it, an assignment to the variable, field or array element
// `expr`; without, `expr` must be a call. Stops at the token after it.
std::unique_ptr<StmtAST> Parser::parseSimpleStatementRest(std::unique_ptr<ExprAST> expr) {
    if (!expr) {
        return nullptr;
    }
    auto* safeNavigation = dynamic_cast<SafeNavExprAST*>(expr.get());
    if (lexer.getCurrentToken() != '=') {
        if (safeNavigation && dynamic_cast<CallExprAST*>(safeNavigation->getAccess())) {
            return std::make_unique<SafeCallStmtAST>(std::unique_ptr<SafeNavExprAST>(static_cast<SafeNavExprAST*>(expr.release())));
        }
        if (!dynamic_cast<CallExprAST*>(expr.get())) {
            std::cerr << "Error: Only assignments and calls can be statements." << std::endl;
            return nullptr;
        }
        return std::make_unique<CallStmtAST>(std::unique_ptr<CallExprAST>(static_cast<CallExprAST*>(expr.release())));
    }
    if (safeNavigation) {
        std::cerr << "Error: A field can't be assigned through '?.': test the object for null first." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    auto value = parseExpression();
    if (!value) {
        return nullptr;
    }
    if (auto* identifier = dynamic_cast<IdentifierExprAST*>(expr.get())) {
        return std::make_unique<AssignmentStmtAST>(nullptr, identifier->getName(), std::move(value));
    }
    if (auto* member = dynamic_cast<MemberExprAST*>(expr.get())) {
        return std::make_unique<AssignmentStmtAST>(member->takeOperand(), member->getMember(), std::move(value));
    }
    if (auto* element = dynamic_cast<IndexExprAST*>(expr.get())) {
        return std::make_unique<IndexAssignStmtAST>(element->takeOperand(), element->takeIndex(), std::move(value));
    }
    std::cerr << "Error: Only a variable, a field or an array element can be assigned." << std::endl;
    return nullptr;
}

// do <statement> while (<condition>);
std::unique_ptr<StmtAST> Parser::parseDoWhileStatement() {
    lexer.getNextToken(); // consume 'do'
    auto body = parseStatement();
    if (!body) {
        return nullptr;
    }

    if (lexer.getCurrentToken() != tok_while) {
        std::cerr << "Error: Expected 'while' after do-while body." << std::endl;
        return nullptr;
    }

    if (lexer.getNextToken() != '(') {
        std::cerr << "Error: Expected '(' after while in do-while." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    auto condition = parseExpression();
    if (!condition) {
        return nullptr;
    }

    if (lexer.getCurrentToken() != ')') {
        std::cerr << "Error: Expected ')' after do-while condition." << std::endl;
        return nullptr;
    }

    if (lexer.getNextToken() != ';') {
        std::cerr << "Error: Expected ';' after do-while condition." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    return std::make_unique<DoWhileStmtAST>(std::move(body), std::move(condition));
}

// for (<init>; <condition>; <update>) <statement>
// init is a variable declaration or an assignment; every part may be empty.
// for (<type> <name> : <start>..<end>) <statement> is a range loop, and
// for (<type> <name> : <array or str>) <statement> a for-each loop.
std::unique_ptr<StmtAST> Parser::parseForStatement() {
    if (lexer.getNextToken() != '(') {
        std::cerr << "Error: Expected '(' after for." << std::endl;
        return nullptr;
    }

    int16_t currentToken = lexer.getNextToken();

    std::unique_ptr<StmtAST> init;
    if (currentToken == ';') {
        lexer.getNextToken();
    } else if (TokenUtils::isPrimitiveTypeToken(currentToken)) {
        auto variableType = parseVariableType();
        if (!variableType) {
            return nullptr;
        }
        if (lexer.getCurrentToken() != tok_identifier) {
            std::cerr << "Error: Expected variable name identifier in for loop." << std::endl;
            return nullptr;
        }
        const std::string variableName = lexer.getIdentifierName();

        if (lexer.getNextToken() == ':') {
            lexer.getNextToken();
            return parseForColonRest(std::move(variableType), variableName);
        }

        init = parseVariableDeclarationRest(std::move(variableType), variableName); // consumes its ';'
        if (!init) {
            return nullptr;
        }
    } else if (currentToken == tok_identifier || currentToken == tok_this) {
        std::unique_ptr<TypeAST> classType;
        const std::string name = currentToken == tok_identifier ? lexer.getIdentifierName() : "";
        if (currentToken == tok_identifier && !parseClassDeclarationType(name, classType)) {
            return nullptr;
        }
        if (classType) {
            const std::string variableName = lexer.getIdentifierName();
            if (lexer.getNextToken() == ':') {
                lexer.getNextToken();
                return parseForColonRest(std::move(classType), variableName);
            }
            init = parseVariableDeclarationRest(std::move(classType), variableName); // consumes its ';''
            if (!init) {
                return nullptr;
            }
        } else {
            init = currentToken == tok_identifier ? parseSimpleStatementRest(parsePostfixExpression(parseIdentifierRest(name)))
                                                  : parseSimpleStatement();
            if (!init) {
                return nullptr;
            }
            if (lexer.getCurrentToken() != ';') {
                std::cerr << "Error: Expected ';' after for-loop initializer." << std::endl;
                return nullptr;
            }
            lexer.getNextToken();
        }
    } else {
        std::cerr << "Error: Expected a variable declaration or assignment as for-loop initializer." << std::endl;
        return nullptr;
    }

    std::unique_ptr<ExprAST> condition;
    if (lexer.getCurrentToken() != ';') {
        condition = parseExpression();
        if (!condition) {
            return nullptr;
        }
        if (lexer.getCurrentToken() != ';') {
            std::cerr << "Error: Expected ';' after for-loop condition." << std::endl;
            return nullptr;
        }
    }
    lexer.getNextToken();

    std::unique_ptr<StmtAST> update;
    if (lexer.getCurrentToken() != ')') {
        update = parseSimpleStatement();
        if (!update) {
            return nullptr;
        }
        if (lexer.getCurrentToken() != ')') {
            std::cerr << "Error: Expected ')' after for-loop update." << std::endl;
            return nullptr;
        }
    }
    lexer.getNextToken();

    auto body = parseStatement();
    if (!body) {
        return nullptr;
    }

    return std::make_unique<ForStmtAST>(std::move(init), std::move(condition), std::move(update), std::move(body));
}

// switch (<subject>) { case <constant>: ... default: ... }
// Consecutive labels share one section; statements run until `break` or the
// end of the switch, falling through into later sections like C.
std::unique_ptr<StmtAST> Parser::parseSwitchStatement() {
    if (lexer.getNextToken() != '(') {
        std::cerr << "Error: Expected '(' after switch." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    auto subject = parseExpression();
    if (!subject) {
        return nullptr;
    }

    if (lexer.getCurrentToken() != ')') {
        std::cerr << "Error: Expected ')' after switch value." << std::endl;
        return nullptr;
    }

    if (lexer.getNextToken() != '{') {
        std::cerr << "Error: Expected '{' to open switch body." << std::endl;
        return nullptr;
    }

    std::vector<SwitchSectionAST> sections;
    bool hasDefault = false;
    int16_t currentToken = lexer.getNextToken();

    while (currentToken != '}') {
        if (currentToken == tok_case || currentToken == tok_default) {
            // A label after statements starts a new section.
            if (sections.empty() || !sections.back().statements.empty()) {
                sections.emplace_back();
            }

            if (currentToken == tok_case) {
                lexer.getNextToken();
                auto label = parseExpression();
                if (!label) {
                    return nullptr;
                }
                sections.back().labels.push_back(std::move(label));
            } else {
                if (hasDefault) {
                    std::cerr << "Error: A switch can have only one 'default' label." << std::endl;
                    return nullptr;
                }
                hasDefault = true;
                sections.back().isDefault = true;
                lexer.getNextToken();
            }

            if (lexer.getCurrentToken() != ':') {
                std::cerr << "Error: Expected ':' after switch label." << std::endl;
                return nullptr;
            }
            currentToken = lexer.getNextToken();
            continue;
        }

        if (currentToken == tok_eof) {
            std::cerr << "Error: Unterminated switch body." << std::endl;
            return nullptr;
        }

        if (sections.empty()) {
            std::cerr << "Error: Statement in switch body before the first 'case' or 'default' label." << std::endl;
            return nullptr;
        }

        auto statement = parseStatement();
        if (!statement) {
            return nullptr;
        }
        sections.back().statements.push_back(std::move(statement));
        currentToken = lexer.getCurrentToken();
    }

    lexer.getNextToken(); // consume '}'
    return std::make_unique<SwitchStmtAST>(std::move(subject), std::move(sections));
}

// `DefaultLogger.log(value);` (or debug, warn, error), with the current token
// on DefaultLogger.
std::unique_ptr<StmtAST> Parser::parseLoggerCall() {
    if (lexer.getIdentifierName() == "Defaultlogger") {
        std::cerr << "Error: Defaultlogger.logln was renamed to DefaultLogger.log." << std::endl;
        return nullptr;
    }
    if (lexer.getNextToken() != '.') {
        std::cerr << "Error: Expected '.' after DefaultLogger." << std::endl;
        return nullptr;
    }

    static const std::map<std::string, PrintStmtAST::Level> levels = {
        {"log", PrintStmtAST::LOG},
        {"debug", PrintStmtAST::DEBUG},
        {"warn", PrintStmtAST::WARN},
        {"error", PrintStmtAST::ERROR},
    };
    auto level = levels.end();
    if (lexer.getNextToken() == tok_identifier) {
        level = levels.find(lexer.getIdentifierName());
    }
    if (level == levels.end()) {
        std::cerr << "Error: DefaultLogger has the methods log, debug, warn and error." << std::endl;
        return nullptr;
    }
    const std::string call = "DefaultLogger." + level->first;

    if (lexer.getNextToken() != '(') {
        std::cerr << "Error: Expected '(' in " << call << " call." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    auto loggedValue = parseExpression();
    if (!loggedValue) {
        return nullptr;
    }

    if (lexer.getCurrentToken() != ')') {
        std::cerr << "Error: Expected ')' in " << call << " call." << std::endl;
        return nullptr;
    }

    if (lexer.getNextToken() != ';') {
        std::cerr << "Error: Expected ';' after " << call << " call." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    return std::make_unique<PrintStmtAST>(level->second, std::move(loggedValue));
}

// Parses the argument list of a call `name(args)` or `receiver.name(args)`,
// starting at the '('. Moves past the ')'.
std::unique_ptr<CallExprAST> Parser::parseCallRest(std::unique_ptr<ExprAST> receiver, const std::string &name) {
    std::vector<std::unique_ptr<ExprAST>> args;
    if (!parseArguments(name, args)) {
        return nullptr;
    }
    return std::make_unique<CallExprAST>(std::move(receiver), name, std::move(args));
}

// Parses an argument list `(a, b)`, starting at the '('. Moves past the ')'.
// `callee` names what is called in error messages.
bool Parser::parseArguments(const std::string &callee, std::vector<std::unique_ptr<ExprAST>> &args) {
    lexer.getNextToken(); // move past '('
    while (lexer.getCurrentToken() != ')') {
        auto arg = parseExpression();
        if (!arg) {
            return false;
        }
        args.push_back(std::move(arg));

        if (lexer.getCurrentToken() == ',') {
            lexer.getNextToken();
        } else if (lexer.getCurrentToken() != ')') {
            std::cerr << "Error: Expected ',' or ')' in the arguments of '" << callee << "'." << std::endl;
            return false;
        }
    }
    lexer.getNextToken(); // move past ')'
    return true;
}

// return; or return <value>;
std::unique_ptr<StmtAST> Parser::parseReturnStatement() {
    std::unique_ptr<ExprAST> value;
    if (lexer.getNextToken() != ';') {
        value = parseExpression();
        if (!value) {
            return nullptr;
        }
        if (lexer.getCurrentToken() != ';') {
            std::cerr << "Error: Expected ';' after return value." << std::endl;
            return nullptr;
        }
    }
    lexer.getNextToken(); // move past ';'
    return std::make_unique<ReturnStmtAST>(std::move(value));
}
