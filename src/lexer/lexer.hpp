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

        // Where the lexer is: `mark` it at a keyword, and `reset` to the mark
        // to read the same tokens again (the values of the token at the mark
        // aren't restored, so it must be one without a value).
        struct Position {
            size_t index;
            int16_t token;
        };
        Position mark() const { return {currentIndex, currentToken}; }
        void reset(Position position);
        // Makes a current `>>` a single `>`, as if its first `>` was read
        // already: `Box<Box<i32>>` closes two type argument lists.
        void splitShiftRight();

        // Value retrieval based on token type
        uint64_t getIntegerValue();
        const std::string& getFloatText();
        bool getBoolValue();
        uint32_t getCharValue();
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
        uint32_t charValue; // a Unicode scalar value
        std::string stringValue;

        // Identifier storage
        std::string identifierName;
        
        // Keyword lookup table
        static std::unordered_map<std::string, Token> keywords;
        
        // Helper methods
        Token getKeywordToken(const std::string& identifier);
        Token lexNumber(int firstChar);
        bool readCharacter(char quote, uint32_t& out);
        Token finishIntegerLiteral(const std::string& digits, int base);
};
