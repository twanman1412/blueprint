#include <iostream>
#include <unordered_map>
#include <cctype>
#include <cerrno>
#include <cstdlib>

#include "lexer.hpp"
#include "tokens.hpp"

// Initialize the keyword lookup table
std::unordered_map<std::string, Token> Lexer::keywords = {
    // Primitive types
    {"i8", tok_i8},
    {"i16", tok_i16},
    {"i32", tok_i32},
    {"i64", tok_i64},
    {"u8", tok_u8},
    {"u16", tok_u16},
    {"u32", tok_u32},
    {"u64", tok_u64},
    {"f32", tok_f32},
    {"f64", tok_f64},
    {"fr32", tok_fr32},
    {"fr64", tok_fr64},
    {"bool", tok_bool}, 
	{"char", tok_char}, 
	{"void", tok_void},
    {"str",  tok_str},
    
    // Literals
    {"true", tok_true}, 
	{"false", tok_false},
    
    // Declaration keywords
    {"class", tok_class},
    {"new",   tok_new},
    
    // Control flow
    {"if", tok_if}, 
	{"else", tok_else}, 
	{"while", tok_while}, 
	{"do", tok_do},
	{"for", tok_for},
	{"switch", tok_switch},
	{"case", tok_case},
	{"default", tok_default},
	{"break", tok_break},
	{"continue", tok_continue},

	// Access modifiers
	{"public", tok_public},
	};

Lexer::Lexer(std::string sourceCode) : source(sourceCode) {
	this->currentToken = 0;
}

char Lexer::getchar() {
	if (currentIndex >= source.size()) {
		return EOF;
	}
	return source[currentIndex++];
}

int16_t Lexer::getNextToken() {
    int lastChar = ' ';

    while (isspace(lastChar))
        lastChar = this->getchar();

    if (lastChar == EOF) {
        return tok_eof;
	}

    if (isalpha(lastChar)) {
        std::string identifierStr;
        do {
            identifierStr += lastChar;
            lastChar = this->getchar();
        } while (isalnum(lastChar));
		ungetCurrentToken(); // Put back the last read character

        this->currentToken = getKeywordToken(identifierStr);
		if (this->currentToken == tok_true) {
			this->boolValue = true;
		} else if (this->currentToken == tok_false) {
			this->boolValue = false;
		}
		return this->currentToken;
    }

    const bool dotStartsFloat = lastChar == '.' && currentIndex < source.size() && isdigit(source[currentIndex]);
    if (isdigit(lastChar) || dotStartsFloat) {
        this->currentToken = lexNumber(lastChar);
        return this->currentToken;
    }

    if (lastChar == '.' && currentIndex < source.size() && source[currentIndex] == '.') {
        this->getchar(); // second '.'
        if (currentIndex < source.size() && source[currentIndex] == '=') {
            this->getchar();
            this->currentToken = tok_range_inclusive;
        } else {
            this->currentToken = tok_range;
        }
        return this->currentToken;
    }

    if (lastChar == '/') {
        char nextChar = this->getchar();
        if (nextChar == '/') {
            // Single line comment
            do {
                lastChar = this->getchar();
            } while (lastChar != EOF && lastChar != '\n' && lastChar != '\r');

            if (lastChar != EOF)
                return getNextToken();
        } else if (nextChar == '*') {
            // Multi-line comment
            while (true) {
                lastChar = this->getchar();
                if (lastChar == EOF)
                    return tok_eof;
                if (lastChar == '*') {
                    lastChar = this->getchar();
                    if (lastChar == '/')
                        break;
                }
            }
            return getNextToken();
        }

		ungetCurrentToken();
		this->currentToken = '/';
		return this->currentToken;
    }

    if (lastChar == '\'') {
        char value = this->getchar();
        char closing = this->getchar();
        if (value == EOF || closing != '\'') {
            std::cerr << "Error: Invalid char literal." << std::endl;
            return tok_eof;
        }

        this->charValue = value;
        this->currentToken = tok_char_literal;
        return this->currentToken;
    }

    if (lastChar == '=') {
        char nextChar = this->getchar();
        if (nextChar == '=') {
            this->currentToken = tok_equal_equal;
            return this->currentToken;
        }
        ungetCurrentToken();
    }

    if (lastChar == '!') {
        char nextChar = this->getchar();
        if (nextChar == '=') {
            this->currentToken = tok_not_equal;
            return this->currentToken;
        }
        ungetCurrentToken();
    }

    if (lastChar == '<') {
        char nextChar = this->getchar();
        if (nextChar == '=') {
            this->currentToken = tok_less_equal;
            return this->currentToken;
        }
        if (nextChar == '<') {
            this->currentToken = tok_shift_left;
            return this->currentToken;
        }
        ungetCurrentToken();
    }

    if (lastChar == '>') {
        char nextChar = this->getchar();
        if (nextChar == '=') {
            this->currentToken = tok_greater_equal;
            return this->currentToken;
        }
        if (nextChar == '>') {
            this->currentToken = tok_shift_right;
            return this->currentToken;
        }
        ungetCurrentToken();
    }

    if (lastChar == '&') {
        char nextChar = this->getchar();
        if (nextChar == '&') {
            this->currentToken = tok_and_and;
            return this->currentToken;
        }
        ungetCurrentToken();
    }

    if (lastChar == '|') {
        char nextChar = this->getchar();
        if (nextChar == '|') {
            this->currentToken = tok_or_or;
            return this->currentToken;
        }
        ungetCurrentToken();
    }

    if (lastChar == '"') {
        std::string strContent;
        while (true) {
            char c = this->getchar();
            if (c == EOF || c == '\n') {
                std::cerr << "Error: Unterminated string literal." << std::endl;
                return tok_eof;
            }
            if (c == '"') break;
            if (c == '\\') {
                char escaped = this->getchar();
                switch (escaped) {
                    case '"':  strContent += '"';  break;
                    case '\\': strContent += '\\'; break;
                    case 'n':  strContent += '\n'; break;
                    case 't':  strContent += '\t'; break;
                    case 'r':  strContent += '\r'; break;
                    default:
                        strContent += '\\';
                        strContent += escaped;
                        break;
                }
            } else {
                strContent += c;
            }
        }
        this->stringValue = strContent;
        this->currentToken = tok_str_literal;
        return this->currentToken;
    }

	this->currentToken = lastChar;
    return lastChar;
}

// Reads an integer or decimal literal that starts with `firstChar`:
// `42`, `3.25`, `.5`, or hexadecimal `0xFF` and binary `0b1010`. Literals
// have no suffixes and no sign, and an integer literal must fit a u64.
Token Lexer::lexNumber(int firstChar) {
    if (firstChar == '0' && currentIndex < source.size()) {
        const char prefix = source[currentIndex];
        const int base = (prefix == 'x' || prefix == 'X') ? 16 : (prefix == 'b' || prefix == 'B') ? 2 : 0;
        if (base != 0) {
            this->getchar(); // the x or b
            std::string digits;
            while (currentIndex < source.size() && isalnum(static_cast<unsigned char>(source[currentIndex]))) {
                digits += this->getchar();
            }
            const bool valid = !digits.empty() && digits.find_first_not_of(base == 16 ? "0123456789abcdefABCDEF" : "01") == std::string::npos;
            if (!valid) {
                std::cerr << "Error: Invalid " << (base == 16 ? "hexadecimal" : "binary") << " literal '0" << prefix << digits << "'." << std::endl;
                return tok_eof;
            }
            return finishIntegerLiteral(digits, base);
        }
    }

    int lastChar = firstChar;
    std::string numStr;
    bool isFloat = false;
    do {
        // `0..n` is a range: the dots belong to the `..` token.
        if (lastChar == '.' && currentIndex < source.size() && source[currentIndex] == '.') {
            break;
        }
        if (lastChar == '.' && !isFloat) {
            isFloat = true;
        } else if (lastChar == '.' && isFloat) {
            std::cerr << "Error: Invalid number format with multiple decimal points." << std::endl;
            return tok_eof;
        }

        numStr += lastChar;
        lastChar = this->getchar();
    } while (isdigit(lastChar) || lastChar == '.');

    ungetCurrentToken();

    if (isFloat) {
        this->floatText = numStr;
        return tok_float_literal;
    }
    return finishIntegerLiteral(numStr, 10);
}

Token Lexer::finishIntegerLiteral(const std::string& digits, int base) {
    errno = 0;
    this->integerValue = strtoull(digits.c_str(), nullptr, base);
    if (errno == ERANGE) {
        std::cerr << "Error: Integer literal '" << digits << "' is too large (the largest is 18446744073709551615)." << std::endl;
        return tok_eof;
    }
    return tok_integer_literal;
}

void Lexer::ungetCurrentToken() {
	this->currentIndex--;
}

int16_t Lexer::getCurrentToken() {
    return this->currentToken;
}

uint64_t Lexer::getIntegerValue() {
	return this->integerValue;
}

const std::string& Lexer::getFloatText() {
	return this->floatText;
}

bool Lexer::getBoolValue() {
    return this->boolValue;
}

char Lexer::getCharValue() {
    return this->charValue;
}

std::string Lexer::getStringValue() {
    return this->stringValue;
}

std::string Lexer::getIdentifierName() {
    return this->identifierName;
}

Token Lexer::getKeywordToken(const std::string& identifier) {
    auto it = keywords.find(identifier);
    if (it != keywords.end()) {
        return it->second;
    } else { 
        this->identifierName = identifier;
        return tok_identifier;              
    }
}
