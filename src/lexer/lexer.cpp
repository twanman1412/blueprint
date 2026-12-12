#include <iostream>
#include <unordered_map>
#include <cctype>
#include <cerrno>
#include <cstdlib>

#include "lexer.hpp"
#include "tokens.hpp"
#include "utf8.hpp"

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
    {"null", tok_null},
    {"as", tok_as},
    {"instanceof", tok_instanceof},
    
    // Declaration keywords
    {"class", tok_class},
    {"new",   tok_new},
    {"this",  tok_this},
    {"super", tok_super},
    {"abstract", tok_abstract},
    {"final", tok_final},
    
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
	{"return", tok_return},

	// Access modifiers
	{"public", tok_public},
	{"static", tok_static},
	{"private", tok_private},
	{"protected", tok_protected},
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
        return this->currentToken = tok_eof;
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
                    return this->currentToken = tok_eof;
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
        uint32_t value = 0;
        if (!readCharacter('\'', value)) {
            return this->currentToken = tok_eof;
        }
        if (this->getchar() != '\'') {
            std::cerr << "Error: A char literal holds exactly one character; use \" for a str." << std::endl;
            return this->currentToken = tok_eof;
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

    if (lastChar == '?') {
        char nextChar = this->getchar();
        if (nextChar == '.') {
            this->currentToken = tok_safe_dot;
            return this->currentToken;
        }
        if (nextChar == '?') {
            this->currentToken = tok_coalesce;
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
            if (currentIndex >= source.size() || source[currentIndex] == '\n') {
                std::cerr << "Error: Unterminated string literal." << std::endl;
                return this->currentToken = tok_eof;
            }
            if (source[currentIndex] == '"') {
                this->getchar();
                break;
            }
            uint32_t value = 0;
            if (!readCharacter('"', value)) {
                return this->currentToken = tok_eof;
            }
            if (value == 0) {
                std::cerr << "Error: A str literal can't contain the character U+0000." << std::endl;
                return this->currentToken = tok_eof;
            }
            utf8::append(strContent, value);
        }
        this->stringValue = strContent;
        this->currentToken = tok_str_literal;
        return this->currentToken;
    }

	this->currentToken = lastChar;
    return lastChar;
}

// Reads one character of a char or str literal (closed by `quote`): an escape
// (\n, \t, \r, \0, \\, \', \", or \u{1F600} with 1 to 6 hex digits) or one
// UTF-8 encoded character of the source. The result is a Unicode scalar value.
bool Lexer::readCharacter(char quote, uint32_t& out) {
    if (currentIndex >= source.size() || source[currentIndex] == quote) {
        std::cerr << "Error: Empty char literal." << std::endl;
        return false;
    }
    const unsigned char first = static_cast<unsigned char>(this->getchar());

    if (first == '\\') {
        if (currentIndex >= source.size()) {
            std::cerr << "Error: Unterminated escape sequence." << std::endl;
            return false;
        }
        const char escaped = this->getchar();
        switch (escaped) {
            case 'n': out = '\n'; return true;
            case 't': out = '\t'; return true;
            case 'r': out = '\r'; return true;
            case '0': out = 0; return true;
            case '\\': out = '\\'; return true;
            case '\'': out = '\''; return true;
            case '"': out = '"'; return true;
            case 'u': {
                std::string digits;
                bool closed = false;
                if (currentIndex < source.size() && source[currentIndex] == '{') {
                    this->getchar();
                    while (currentIndex < source.size() && isxdigit(static_cast<unsigned char>(source[currentIndex])) && digits.size() < 7) {
                        digits += this->getchar();
                    }
                    if (currentIndex < source.size() && source[currentIndex] == '}') {
                        this->getchar();
                        closed = true;
                    }
                }
                if (!closed || digits.empty() || digits.size() > 6) {
                    std::cerr << "Error: Invalid escape; write \\u{...} with 1 to 6 hexadecimal digits." << std::endl;
                    return false;
                }
                out = static_cast<uint32_t>(strtoul(digits.c_str(), nullptr, 16));
                if (!utf8::isScalarValue(out)) {
                    std::cerr << "Error: \\u{" << digits << "} is not a Unicode scalar value." << std::endl;
                    return false;
                }
                return true;
            }
            default:
                std::cerr << "Error: Unknown escape sequence '\\" << escaped << "'." << std::endl;
                return false;
        }
    }

    // One UTF-8 sequence: the lead byte gives its length.
    int length = 0;
    uint32_t codePoint = 0;
    if (first < 0x80) {
        out = first;
        return true;
    } else if ((first & 0xE0) == 0xC0) {
        length = 2;
        codePoint = first & 0x1F;
    } else if ((first & 0xF0) == 0xE0) {
        length = 3;
        codePoint = first & 0x0F;
    } else if ((first & 0xF8) == 0xF0) {
        length = 4;
        codePoint = first & 0x07;
    } else {
        std::cerr << "Error: Invalid UTF-8 in the source file." << std::endl;
        return false;
    }
    for (int i = 1; i < length; i++) {
        if (currentIndex >= source.size() || (static_cast<unsigned char>(source[currentIndex]) & 0xC0) != 0x80) {
            std::cerr << "Error: Invalid UTF-8 in the source file." << std::endl;
            return false;
        }
        codePoint = (codePoint << 6) | (static_cast<unsigned char>(this->getchar()) & 0x3F);
    }
    // Overlong encodings and surrogates aren't valid UTF-8.
    static const uint32_t minimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (codePoint < minimum[length] || !utf8::isScalarValue(codePoint)) {
        std::cerr << "Error: Invalid UTF-8 in the source file." << std::endl;
        return false;
    }
    out = codePoint;
    return true;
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

void Lexer::reset(const Position& position) {
	this->currentIndex = position.index;
	this->currentToken = position.token;
	this->identifierName = position.identifier;
}

void Lexer::splitShiftRight() {
	if (this->currentToken == tok_shift_right) {
		this->currentToken = '>';
	}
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

uint32_t Lexer::getCharValue() {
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
