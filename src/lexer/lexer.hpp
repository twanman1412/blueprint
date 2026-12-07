#pragma once

#include <string>
#include <unordered_map>
#include <cstdint>

#include "tokens.hpp"

class Lexer {

    public:
        Lexer(std::string sourceCode);
        ~Lexer() = default;

        // Token management
        int16_t getNextToken();
		void ungetCurrentToken();
        int16_t getCurrentToken();

        // Value retrieval based on token type
        uint64_t getIntegerValue();
        const std::string& getFloatText();
        bool getBoolValue();
        char getCharValue();
        std::string getStringValue();

        // Identifier retrieval
        std::string getIdentifierName();

    private:
		// Source code to be tokenized
		std::string source;
		size_t currentIndex = 0;
		char getchar();

        // Token state 
        int16_t currentToken;

        // Value storage for different token types
        uint64_t integerValue;
        std::string floatText; // the digits of a decimal literal, read exactly later
        bool boolValue;
        char charValue;
        std::string stringValue;

        // Identifier storage
        std::string identifierName;
        
        // Keyword lookup table
        static std::unordered_map<std::string, Token> keywords;
        
        // Helper methods
        Token getKeywordToken(const std::string& identifier);
        Token lexNumber(int firstChar);
        Token finishIntegerLiteral(const std::string& digits, int base);
};
