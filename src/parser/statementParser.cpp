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
        std::string qualifier;
        std::string name;
        if (!parseQualifiedName(qualifier, name)) {
            return nullptr;
        }
        // `ClassName name = value;` declares a variable of a class type.
        if (qualifier.empty() && lexer.getCurrentToken() == tok_identifier) {
            const std::string variableName = lexer.getIdentifierName();
            lexer.getNextToken();
            return parseVariableDeclarationRest(std::make_unique<ClassTypeAST>(name), variableName);
        }

        std::unique_ptr<StmtAST> statement;
        if (lexer.getCurrentToken() == '(') {
            auto call = parseCallRest(qualifier, name);
            if (!call) {
                return nullptr;
            }
            statement = std::make_unique<CallStmtAST>(std::move(call));
        } else {
            statement = parseAssignmentRest(qualifier, name);
            if (!statement) {
                return nullptr;
            }
        }

        if (lexer.getCurrentToken() != ';') {
            std::cerr << "Error: Expected ';' after statement starting with '" << name << "'." << std::endl;
            return nullptr;
        }

        lexer.getNextToken();
        return statement;
    }

    std::cerr << "Error: Unknown statement starting token." << std::endl;
    return nullptr;
}

// Parses a variable type `T` or `T[]`, starting at the primitive type token.
// Stops at the token after the type.
std::unique_ptr<TypeAST> Parser::parseVariableType() {
    std::unique_ptr<TypeAST> elementType = ParserUtils::getPrimitiveTypeFromToken(lexer.getCurrentToken());
    if (!elementType) {
        std::cerr << "Error: Expected a type." << std::endl;
        return nullptr;
    }

    if (lexer.getNextToken() != '[') {
        return elementType;
    }

    if (lexer.getNextToken() != ']') {
        std::cerr << "Error: Expected ']' to close array type." << std::endl;
        return nullptr;
    }
    lexer.getNextToken();
    return std::make_unique<ArrayTypeAST>(std::move(elementType));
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

// Parses `name` or `Qualifier.name`, starting at the first identifier; an
// unqualified name leaves `qualifier` empty. Moves past the name.
bool Parser::parseQualifiedName(std::string &qualifier, std::string &name) {
    name = lexer.getIdentifierName();
    qualifier.clear();
    if (lexer.getNextToken() == '.') {
        if (lexer.getNextToken() != tok_identifier) {
            std::cerr << "Error: Expected a member name after '" << name << ".'." << std::endl;
            return false;
        }
        qualifier = name;
        name = lexer.getIdentifierName();
        lexer.getNextToken();
    }
    return true;
}

// Parses `name = value`, `Qualifier.name = value` or `name[index] = value`,
// starting at the identifier. Stops at the token after the value: the caller
// checks for `;` (or `)` in a for-loop update clause).
std::unique_ptr<StmtAST> Parser::parseAssignment() {
    if (lexer.getCurrentToken() != tok_identifier) {
        std::cerr << "Error: Expected variable name in assignment." << std::endl;
        return nullptr;
    }

    std::string qualifier;
    std::string identifierName;
    if (!parseQualifiedName(qualifier, identifierName)) {
        return nullptr;
    }
    return parseAssignmentRest(qualifier, identifierName);
}

// Parses the rest of an assignment after the (qualified) variable name.
std::unique_ptr<StmtAST> Parser::parseAssignmentRest(const std::string &qualifier, const std::string &identifierName) {
    int16_t currentToken = lexer.getCurrentToken();
    const std::string displayName = qualifier.empty() ? identifierName : qualifier + "." + identifierName;

    std::unique_ptr<ExprAST> indexExpr;
    if (currentToken == '[' && !qualifier.empty()) {
        std::cerr << "Error: '" << displayName << "' can't be indexed: arrays can't be fields yet." << std::endl;
        return nullptr;
    }
    if (currentToken == '[') {
        lexer.getNextToken();
        indexExpr = parseExpression();
        if (!indexExpr) {
            return nullptr;
        }
        if (lexer.getCurrentToken() != ']') {
            std::cerr << "Error: Expected ']' after array index in assignment." << std::endl;
            return nullptr;
        }
        currentToken = lexer.getNextToken();
    }

    if (currentToken != '=') {
        std::cerr << "Error: Expected '=' in assignment to '" << displayName << "'." << std::endl;
        return nullptr;
    }

    lexer.getNextToken();
    auto valueExpr = parseExpression();
    if (!valueExpr) {
        return nullptr;
    }

    if (indexExpr) {
        return std::make_unique<IndexAssignStmtAST>(identifierName, std::move(indexExpr), std::move(valueExpr));
    }
    return std::make_unique<AssignmentStmtAST>(qualifier, identifierName, std::move(valueExpr));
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
    } else if (currentToken == tok_identifier) {
        init = parseAssignment();
        if (!init) {
            return nullptr;
        }
        if (lexer.getCurrentToken() != ';') {
            std::cerr << "Error: Expected ';' after for-loop initializer." << std::endl;
            return nullptr;
        }
        lexer.getNextToken();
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
        update = parseAssignment();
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

// Parses the argument list of a call `name(args)` or `Qualifier.name(args)`,
// starting at the '('. Moves past the ')'.
std::unique_ptr<CallExprAST> Parser::parseCallRest(const std::string &qualifier, const std::string &name) {
    std::vector<std::unique_ptr<ExprAST>> args;
    if (!parseArguments(name, args)) {
        return nullptr;
    }
    return std::make_unique<CallExprAST>(qualifier, name, std::move(args));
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
