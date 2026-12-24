#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "utils/Log.h"
#include "utils/IO.h"
#include "utils/String.h"
#include "utils/StackTracer.h"

#include "cpu/cpu_addressing_modes.h"
#include "cpu/cpu_instructions.h"

#include "globals/memory_layout.h"

#include "compiler/asm/assembler.h"


Label_t jump_label[MAX_LABELS];
Label_t const_label[MAX_LABELS];

int jump_label_index = 0;
int const_label_index = 0;
int nocache_section = 0;

uint16_t stashed_address = 0x0000;
int stash_calls = 0;        // +1 for every store and -1 for every restore. If the value ever goes beyond [0, 1], a warning is shown


const char* token_type_string[] = {
    [TT_INSTRUCTION]                = "instruction",
    [TT_REGISTER]                   = "register",
    [TT_IMMEDIATE]                  = "immediate",
    [TT_PLUS]                       = "plus",
    [TT_STAR]                       = "star",
    [TT_INDIRECT_IMMEDIATE]         = "indirect_immediate",
    [TT_INDIRECT_REGISTER]          = "indirect_register",
    [TT_INDIRECT_REGISTER_OFFSET]   = "indirect_register_offset",
    [TT_INDIRECT_SCALE_OFFSET]      = "indirect_scale_offset",
    [TT_BRACKET_OPEN]               = "bracket_open",
    [TT_BRACKET_CLOSE]              = "bracket_close", 
    [TT_LABEL]                      = "label",
    [TT_ADDRESS]                    = "address",
    [TT_STORE_ADDRESS]              = "store_address",
    [TT_RESTORE_ADDRESS]            = "restore_address",
    [TT_PAD]                        = "pad", 
    [TT_SEGMENT_CODE]               = "segment_code",
    [TT_SEGMENT_DATA]               = "segment_data",
    [TT_RESERVE]                    = "reserve",
    [TT_INCLUDE]                    = "include",
    [TT_INCBIN]                     = "incbin",
    [TT_TEXT]                       = "text",
    [TT_STRING]                     = "string",
    [TT_NOCACHE]                    = "nocache", 
    [TT_NONOCACHE]                  = "nonocache", 
    [TT_SECTION_START_NOCACHE]      = "section_start_nocache", 
    [TT_SECTION_END_NOCACHE]        = "section_end_nocache", 
    [TT_DB]                         = "db", 
    [TT_DW]                         = "dw"
};

const char* expression_type_string[] = {
    [EXPR_NONE]                     = "none",
    [EXPR_INSTRUCTION]              = "instruction",
    [EXPR_REGISTER]                 = "register",
    [EXPR_IMMEDIATE]                = "immediate",
    [EXPR_INDIRECT_IMMEDIATE]       = "indirect_immediate",
    [EXPR_INDIRECT_REGISTER]        = "indirect_register",
    [EXPR_INDIRECT_REGISTER_OFFSET] = "indirect_register_offset",
    [EXPR_INDIRECT_SCALE_OFFSET]    = "indirect_scale_offset", 
    [EXPR_SEGMENT_DATA]             = "segment_data", 
    [EXPR_SEGMENT_CODE]             = "segment_code", 
    [EXPR_RESERVE]                  = "reserve", 
    [EXPR_INCBIN]                   = "incbin", 
    [EXPR_ADDRESS]                  = "address", 
    [EXPR_STORE_ADDRESS]            = "save_address", 
    [EXPR_RESTORE_ADDRESS]          = "restore_address", 
    [EXPR_SECTION_START_NOCACHE]    = "start_nocache", 
    [EXPR_SECTION_END_NOCACHE]      = "end_nocache", 
    [EXPR_PAD]                      = "pad", 
    [EXPR_DATA]                     = "data", 
    [EXPR_TEXT_DEFINITION]          = "text definition", 
    [EXPR_DEREF_LABEL]              = "deref label", 
};


void assembler_reset(void) {
    jump_label_index = 0;
    const_label_index = 0;
    nocache_section = 0;

    stashed_address = 0x0000;
    stash_calls = 0;
}

char** assembler_split_to_separate_lines(const char text[]) {
    char** lines = split(text, "\n", "");
    return lines;
}

void assembler_remove_comments(char **text[]) { // argument is pointer to text
    int index = 0;
    while ((*text)[index]) {
        unsigned long length = strlen((*text)[index]);
        unsigned long character_index = 0;
        while (character_index < length) {
            if ((*text)[index][character_index] == ';') break;
            character_index ++;
        }
        // here if either ';' found, or end of line
        // now delete all following characters by nulling them
        while (character_index < length) {
            (*text)[index][character_index] = '\0';
            character_index ++;
        }
        index ++;
    }
}

char** assembler_split_to_words(char* lines[], int* token_count) {
    int token_string_index_allocated = 8;
    char** token_string = calloc(token_string_index_allocated, sizeof(char*));
    int count = 0;
    int index = 0;
    while (lines[index]) {
        char** line_token_string = split(lines[index], "\t, []%*#", "[]%*#");
        free(lines[index]);
        int index2 = 0;
        while (line_token_string[index2]) {
            if (count >= token_string_index_allocated) {
                token_string_index_allocated *= 2;
                token_string = realloc(token_string, sizeof(char*) * token_string_index_allocated);
                if (!token_string) {
                    fprintf(stderr, "Memory allocation failed\n");
                    exit(1);
                }
            }
            token_string[count] = line_token_string[index2];
            (count)++;
            index2++;
        }
        free(line_token_string);
        index++;
    }
    *token_count = count;

    if (count >= token_string_index_allocated) {
        token_string_index_allocated *= 2;
        token_string = realloc(token_string, sizeof(char*) * token_string_index_allocated);
        if (!token_string) {
            fprintf(stderr, "Memory allocation failed\n");
            exit(1);
        }
    }
    token_string[count] = NULL;

    free(lines);

    return token_string;
}



Token_t* assembler_parse_words(char** word, int word_count, int* token_count) {
    Token_t* token = calloc(word_count, sizeof(Token_t));
    for (int i = 0; i < word_count; i++) {
        snprintf(token[i].raw, MAX_TOKEN_LENGTH, "%s", word[i]);
        token[i].type = -1;
        if (token[i].raw[0] == '.') {
            if (strcmp(&token[i].raw[1], "address") == 0) {
                token[i].type = TT_ADDRESS;
            } else if (strcmp(&token[i].raw[1], "store_address") == 0) {
                token[i].type = TT_STORE_ADDRESS;
            } else if (strcmp(&token[i].raw[1], "restore_address") == 0) {
                token[i].type = TT_RESTORE_ADDRESS;
            } else if (strcmp(&token[i].raw[1], "pad") == 0) {
                token[i].type = TT_PAD;
            } else if (strcmp(&token[i].raw[1], "code") == 0) {
                token[i].type = TT_SEGMENT_CODE;
            } else if (strcmp(&token[i].raw[1], "data") == 0) {
                token[i].type = TT_SEGMENT_DATA;
            } else if (strcmp(&token[i].raw[1], "include") == 0) {
                token[i].type = TT_INCLUDE;
            } else if (strcmp(&token[i].raw[1], "incbin") == 0) {
                token[i].type = TT_INCBIN;
            } else if (strcmp(&token[i].raw[1], "text") == 0) {
                token[i].type = TT_TEXT;
            } else if (strcmp(&token[i].raw[1], "reserve") == 0) {
                token[i].type = TT_RESERVE;
            } else if (strcmp(&token[i].raw[1], "start_nocache") == 0) {
                token[i].type = TT_SECTION_START_NOCACHE;
            } else if (strcmp(&token[i].raw[1], "end_nocache") == 0) {
                token[i].type = TT_SECTION_END_NOCACHE;
            } else if (strcmp(&token[i].raw[1], "db") == 0) {
                token[i].type = TT_DB;
            } else if (strcmp(&token[i].raw[1], "dw") == 0) {
                token[i].type = TT_DW;
            } else {
                token[i].type = TT_LABEL;
            }
        } else if (token[i].raw[0] == '[') {
            token[i].type = TT_BRACKET_OPEN;
        } else if (token[i].raw[0] == ']') {
            token[i].type = TT_BRACKET_CLOSE;
        } else if (string_is_asm_immediate(token[i].raw) || token[i].raw[0] == '_') {
            token[i].type = TT_IMMEDIATE;
        } else if (token[i].raw[0] == '+') {
            token[i].type = TT_PLUS;
        } else if (token[i].raw[0] == '*') {
            token[i].type = TT_STAR;
        } else if (token[i].raw[0] == 'r' && contains(token[i].raw[1], "0123")) {
            token[i].type = TT_REGISTER;
        } else if (token[i].raw[0] == 's' && token[i].raw[1] == 'p') {
            token[i].type = TT_REGISTER;
        } else if (token[i].raw[0] == 'f' && token[i].raw[1] == 'p') {
            token[i].type = TT_REGISTER;
        } else if (token[i].raw[0] == 'p' && token[i].raw[1] == 'c') {
            token[i].type = TT_REGISTER;
        } else if (string_is_string(token[i].raw)) {
            token[i].type = TT_STRING;
        } else if (word[i][0] == '%' || strcmp(&word[i][0], "nc") == 0) {
            token[i].type = TT_NOCACHE;
        } else if (word[i][0] == '#' || strcmp(&word[i][0], "c") == 0) {
            token[i].type = TT_NONOCACHE;
        } else {
            token[i].type = TT_INSTRUCTION; // TODO: check if its really part of the mnemonic vocab
        }
    }

    if (token_count) {
        *token_count = word_count;
    }

    return token;
}

Expression_t* assembler_parse_token(Token_t* tokens, int token_count, int* expression_count) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] Expression_t* assembler_parse_token(Token_t* tokens=%p, int token_count=%d, int* expression_count=%p)", __FILE__, __LINE__, tokens, token_count, expression_count);
    #endif
    Expression_t* expression = calloc(token_count, sizeof(Expression_t));
    
    int token_index = 0;
    int expression_index = 0;
    while (token_index < token_count) {
        // .label + $ffff
        if (token_index + 2 < token_count &&
            tokens[token_index + 0].type == TT_LABEL &&
            tokens[token_index + 1].type == TT_PLUS &&
            tokens[token_index + 2].type == TT_IMMEDIATE) {

                expression[expression_index].type = EXPR_IMMEDIATE;
                for (int j = 0; j < 3; j++) {
                    expression[expression_index].tokens[j] = tokens[token_index + j];
                }
                expression[expression_index].token_count = 3;
                token_index += 3;
                expression_index ++;
        }
        // * .label
        if (token_index + 1 < token_count &&
            tokens[token_index + 0].type == TT_STAR &&
            tokens[token_index + 1].type == TT_LABEL) {

                expression[expression_index].type = EXPR_DEREF_LABEL;
                for (int j = 0; j < 2; j++) {
                    expression[expression_index].tokens[j] = tokens[token_index + j];
                }
                expression[expression_index].token_count = 2;
                token_index += 2;
                expression_index ++;
        }

        // $ffff
        else if (token_index + 0 < token_count &&
            (tokens[token_index + 0].type == TT_IMMEDIATE || tokens[token_index + 0].type == TT_LABEL)) {

                expression[expression_index].type = EXPR_IMMEDIATE;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].token_count = 1;
                token_index += 1;
                expression_index ++;
        }

        // .db $ffff
        // .dw $1234
        else if (token_index + 1 < token_count &&
            ((tokens[token_index + 0].type == TT_DB || tokens[token_index + 0].type == TT_DW) && 
             tokens[token_index + 1].type == TT_IMMEDIATE)) {

                expression[expression_index].type = EXPR_DATA;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].tokens[1] = tokens[token_index + 1];
                expression[expression_index].token_count = 2;
                token_index += 2;
                expression_index ++;
        }

        // reg
        else if (token_index + 0 < token_count &&
            tokens[token_index + 0].type == TT_REGISTER) {

                expression[expression_index].type = EXPR_REGISTER;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].token_count = 1;
                token_index += 1;
                expression_index ++;
        }

        // [ $ffff ]
        else if (token_index + 2 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            (tokens[token_index + 1].type == TT_IMMEDIATE || tokens[token_index + 1].type == TT_LABEL) &&
            tokens[token_index + 2].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_IMMEDIATE;
                for (int j = 0; j < 3; j++) {
                    expression[expression_index].tokens[j] = tokens[token_index + j];
                }
                expression[expression_index].token_count = 3;
                expression_index ++;
                token_index += 3;
        }

        // [ .label + $ffff ]
        else if (token_index + 4 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            tokens[token_index + 1].type == TT_LABEL &&
            tokens[token_index + 2].type == TT_PLUS &&
            tokens[token_index + 3].type == TT_IMMEDIATE &&
            tokens[token_index + 4].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_IMMEDIATE;
                for (int j = 0; j < 5; j++) {
                    expression[expression_index].tokens[j] = tokens[token_index + j];
                }
                expression[expression_index].token_count = 5;
                expression_index ++;
                token_index += 5;
        }

        // [ reg ]
        else if (token_index + 2 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            tokens[token_index + 1].type == TT_REGISTER &&
            tokens[token_index + 2].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_REGISTER;
                for (int j = 0; j < 3; j++) {
                    expression[expression_index].tokens[j] = tokens[token_index + j];
                }
                expression[expression_index].token_count = 3;
                expression_index ++;
                token_index += 3;
        }

        // [ $xxxx + reg ]
        else if (token_index + 4 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            (tokens[token_index + 1].type == TT_IMMEDIATE || tokens[token_index + 1].type == TT_LABEL) &&
            tokens[token_index + 2].type == TT_PLUS &&
            tokens[token_index + 3].type == TT_REGISTER &&
            tokens[token_index + 4].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_REGISTER_OFFSET;
                for (int j = 0; j < 5; j++) {
                    expression[expression_index].tokens[j] = tokens[token_index + j];
                }
                expression[expression_index].token_count = 5;
                expression_index ++;
                token_index += 5;
        }

        // [ reg + $xxxx ]
        else if (token_index + 4 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            tokens[token_index + 1].type == TT_REGISTER &&
            tokens[token_index + 2].type == TT_PLUS &&
            (tokens[token_index + 3].type == TT_IMMEDIATE || tokens[token_index + 3].type == TT_LABEL) &&
            tokens[token_index + 4].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_REGISTER_OFFSET;

                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 3];
                expression[expression_index].tokens[2] = tokens[token_index + 2];
                expression[expression_index].tokens[3] = tokens[token_index + 1];
                expression[expression_index].tokens[4] = tokens[token_index + 4];

                expression[expression_index].token_count = 5;
                expression_index ++;
                token_index += 5;
        }

        // [ reg - $xxxx ]
        else if (token_index + 4 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            tokens[token_index + 1].type == TT_REGISTER &&
            tokens[token_index + 2].type == TT_MINUS &&
            (tokens[token_index + 3].type == TT_IMMEDIATE || tokens[token_index + 3].type == TT_LABEL) &&
            tokens[token_index + 4].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_REGISTER_OFFSET;

                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 3];
                expression[expression_index].tokens[2] = tokens[token_index + 2];
                expression[expression_index].tokens[3] = tokens[token_index + 1];
                expression[expression_index].tokens[4] = tokens[token_index + 4];

                expression[expression_index].token_count = 5;
                expression_index ++;
                token_index += 5;
        }

        // [ $xxxx + $xx * reg ]
        else if (token_index + 6 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            (tokens[token_index + 1].type == TT_IMMEDIATE || tokens[token_index + 1].type == TT_LABEL) &&
            tokens[token_index + 2].type == TT_PLUS &&
            (tokens[token_index + 3].type == TT_IMMEDIATE || tokens[token_index + 3].type == TT_LABEL) &&
            tokens[token_index + 4].type == TT_STAR &&
            tokens[token_index + 5].type == TT_REGISTER &&
            tokens[token_index + 6].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_SCALE_OFFSET;
                for (int j = 0; j < 7; j++) {
                    expression[expression_index].tokens[j] = tokens[token_index + j];
                }
                expression[expression_index].token_count = 7;
                expression_index ++;
                token_index += 7;
        }

        // [ $xxxx + reg * $xx ]
        else if (token_index + 6 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            (tokens[token_index + 1].type == TT_IMMEDIATE || tokens[token_index + 1].type == TT_LABEL) &&
            tokens[token_index + 2].type == TT_PLUS &&
            tokens[token_index + 3].type == TT_REGISTER &&
            tokens[token_index + 4].type == TT_STAR &&
            (tokens[token_index + 5].type == TT_IMMEDIATE || tokens[token_index + 5].type == TT_LABEL) &&
            tokens[token_index + 6].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_SCALE_OFFSET;
                
                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 1];
                expression[expression_index].tokens[2] = tokens[token_index + 2];
                expression[expression_index].tokens[3] = tokens[token_index + 5];
                expression[expression_index].tokens[4] = tokens[token_index + 4];
                expression[expression_index].tokens[5] = tokens[token_index + 3];
                expression[expression_index].tokens[6] = tokens[token_index + 6];

                expression[expression_index].token_count = 7;
                expression_index ++;
                token_index += 7;
        }

        // [ $xx * reg + $xxxx ]
        else if (token_index + 6 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            (tokens[token_index + 1].type == TT_IMMEDIATE || tokens[token_index + 1].type == TT_LABEL) &&
            tokens[token_index + 2].type == TT_STAR &&
            tokens[token_index + 3].type == TT_REGISTER &&
            tokens[token_index + 4].type == TT_PLUS &&
            (tokens[token_index + 5].type == TT_IMMEDIATE || tokens[token_index + 5].type == TT_LABEL) &&
            tokens[token_index + 6].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_SCALE_OFFSET;
                
                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 5];
                expression[expression_index].tokens[2] = tokens[token_index + 4];
                expression[expression_index].tokens[3] = tokens[token_index + 1];
                expression[expression_index].tokens[4] = tokens[token_index + 2];
                expression[expression_index].tokens[5] = tokens[token_index + 3];
                expression[expression_index].tokens[6] = tokens[token_index + 6];

                expression[expression_index].token_count = 7;
                expression_index ++;
                token_index += 7;
        }

        // [ reg * $xx + $xxxx ]
        else if (token_index + 6 < token_count &&
            tokens[token_index + 0].type == TT_BRACKET_OPEN &&
            tokens[token_index + 1].type == TT_REGISTER &&
            tokens[token_index + 2].type == TT_STAR &&
            (tokens[token_index + 3].type == TT_IMMEDIATE || tokens[token_index + 3].type == TT_LABEL) &&
            tokens[token_index + 4].type == TT_PLUS &&
            (tokens[token_index + 5].type == TT_IMMEDIATE || tokens[token_index + 5].type == TT_LABEL) &&
            tokens[token_index + 6].type == TT_BRACKET_CLOSE) {

                expression[expression_index].type = EXPR_INDIRECT_SCALE_OFFSET;
                
                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 5];
                expression[expression_index].tokens[2] = tokens[token_index + 4];
                expression[expression_index].tokens[3] = tokens[token_index + 3];
                expression[expression_index].tokens[4] = tokens[token_index + 2];
                expression[expression_index].tokens[5] = tokens[token_index + 1];
                expression[expression_index].tokens[6] = tokens[token_index + 6];

                expression[expression_index].token_count = 7;
                expression_index ++;
                token_index += 7;
        }

        // no-cache instruction
        else if (token_index + 1 < token_count &&
            tokens[token_index + 0].type == TT_NOCACHE &&
            tokens[token_index + 1].type == TT_INSTRUCTION) {

                expression[expression_index].type = EXPR_INSTRUCTION;
                // here no-cache modifier is token AFTER instruction
                expression[expression_index].tokens[0] = tokens[token_index + 1];
                expression[expression_index].tokens[1] = tokens[token_index + 0];
                expression[expression_index].token_count = 2;
                token_index += 2;
                expression_index ++;
        }

        // no-no-cache instruction
        else if (token_index + 1 < token_count &&
            tokens[token_index + 0].type == TT_NONOCACHE &&
            tokens[token_index + 1].type == TT_INSTRUCTION) {

                expression[expression_index].type = EXPR_INSTRUCTION;
                // here no.no-cache modifier is token AFTER instruction
                expression[expression_index].tokens[0] = tokens[token_index + 1];
                expression[expression_index].tokens[1] = tokens[token_index + 0];
                expression[expression_index].token_count = 2;
                token_index += 2;
                expression_index ++;
        }

        // instruction
        else if (token_index + 0 < token_count &&
            tokens[token_index + 0].type == TT_INSTRUCTION) {

                expression[expression_index].type = EXPR_INSTRUCTION;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].token_count = 1;
                token_index += 1;
                expression_index ++;
        }

        // .address $ffff
        else if (token_index + 1 < token_count &&
            tokens[token_index + 0].type == TT_ADDRESS &&
            (tokens[token_index + 1].type == TT_IMMEDIATE || tokens[token_index + 1].type == TT_LABEL)) {
                expression[expression_index].type = EXPR_ADDRESS;
                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 1];
                expression[expression_index].token_count = 2;
                token_index += 2;
                expression_index ++;
        }

        // .store_address
        else if (token_index + 0 < token_count &&
            tokens[token_index + 0].type == TT_STORE_ADDRESS) {

                expression[expression_index].type = EXPR_STORE_ADDRESS;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].token_count = 1;
                token_index += 1;
                expression_index ++;
        }

        // .restore_address
        else if (token_index + 0 < token_count &&
            tokens[token_index + 0].type == TT_RESTORE_ADDRESS) {
                
                expression[expression_index].type = EXPR_RESTORE_ADDRESS;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].token_count = 1;
                token_index += 1;
                expression_index ++;
        }

        // .pad $0010
        else if (token_index + 1 < token_count &&
            tokens[token_index + 0].type == TT_PAD &&
            tokens[token_index + 1].type == TT_IMMEDIATE) {

                expression[expression_index].type = EXPR_PAD;
                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 1];
                expression[expression_index].token_count = 2;
                token_index += 2;
                expression_index ++;
        }

        // .start_nocache
        else if (token_index + 0 < token_count &&
            tokens[token_index + 0].type == TT_SECTION_START_NOCACHE) {

                expression[expression_index].type = EXPR_SECTION_START_NOCACHE;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].token_count = 1;
                token_index += 1;
                expression_index ++;
        }

        // .end_nocache
        else if (token_index + 0 < token_count &&
            tokens[token_index + 0].type == TT_SECTION_END_NOCACHE) {

                expression[expression_index].type = EXPR_SECTION_END_NOCACHE;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].token_count = 1;
                token_index += 1;
                expression_index ++;
        }

        // .data
        else if (token_index + 0 < token_count &&
            tokens[token_index + 0].type == TT_SEGMENT_DATA) {

                expression[expression_index].type = EXPR_SEGMENT_DATA;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].token_count = 1;
                token_index += 1;
                expression_index ++;
        }

        // .code
        else if (token_index + 0 < token_count &&
            tokens[token_index + 0].type == TT_SEGMENT_CODE) {

                expression[expression_index].type = EXPR_SEGMENT_CODE;
                expression[expression_index].tokens[0] = tokens[token_index];
                expression[expression_index].token_count = 1;
                token_index += 1;
                expression_index ++;
        }

        // .reserve $ffff
        else if (token_index + 1 < token_count &&
            tokens[token_index + 0].type == TT_RESERVE &&
            tokens[token_index + 1].type == TT_IMMEDIATE) {

                expression[expression_index].type = EXPR_RESERVE;
                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 1];
                expression[expression_index].token_count = 2;
                token_index += 2;
                expression_index ++;
        }

        // .incbin "..."
        else if (token_index + 0 < token_count &&
            tokens[token_index + 0].type == TT_INCBIN &&
            tokens[token_index + 1].type == TT_STRING) {

                expression[expression_index].type = EXPR_INCBIN;
                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 1];
                expression[expression_index].token_count = 2;
                token_index += 2;
                expression_index ++;
        }

        // .text "..."
        else if (token_index + 1 < token_count &&
            tokens[token_index + 0].type == TT_TEXT &&
            tokens[token_index + 1].type == TT_STRING) {

                expression[expression_index].type = EXPR_TEXT_DEFINITION;
                expression[expression_index].tokens[0] = tokens[token_index + 0];
                expression[expression_index].tokens[1] = tokens[token_index + 1];
                expression[expression_index].token_count = 2;
                token_index += 2;
                expression_index ++;
        }

        // failure
        else {
            log_msg(LP_ERROR, "ASSEMBLER: Parsing tokens: Faulty expression! [%s:%d]", __FILE__, __LINE__);
            log_msg(LP_INFO, "ASSEMBLER: Parsing tokens: Previous Expression: \"%s\"", expression_type_string[expression[expression_index - 1].type]);
            log_msg(LP_INFO, "ASSEMBLER: Parsing tokens: Here is a breakdown of all the tokens:");
            for (int i = ((token_index - 8 > 0) ? (token_index - 8) : 0); i < ((token_index + 8 < token_count) ? (token_index + 8) : token_count); i++) {
                log_msg(LP_INFO, "ASSEMBLER: Parsing tokens: Token %d :: [%s] \"%s\"", i + 1, token_type_string[tokens[i].type], tokens[i].raw);
                if (i == token_index) {
                    log_msg(LP_NOTICE, "ASSEMBLER: Parsing tokens: ^^^ The sequence of tokens, starting with the upper one, is unknown ^^^");
                }
            }
            //exit(1);
            #ifdef STACKTRACE_SAFEGUARD
                stacktrace_print();
                stacktrace_free();
            #endif
            return NULL;
            token_index ++;
        }
    }
    
    if (expression_count) {
        *expression_count = expression_index;
    }

    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return expression;
}


Instruction_t* assembler_parse_expression(Expression_t* expression, int expression_count, int* instruction_count, uint16_t** segment, int* segment_count, AssembleOption_t options) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] Instruction_t* assembler_parse_expression(Expression_t* expression=%p, int expression_count=%d, int* instruction_count=%p, uint16_t** segment=%p, int* segment_count=%p, AssembleOption_t options=0o%o)", __FILE__, __LINE__, expression, expression_count, instruction_count, segment, segment_count, options);
    #endif
    int allocated_instructions = 16;
    Instruction_t* instruction = calloc(allocated_instructions, sizeof(Instruction_t));
    instruction[0].instruction = -1;

    int expression_index = 0;
    int instruction_index = 0;
    int byte_index = 0;
    //int is_label = 0;

    typedef enum {CODE, DATA} Mode_t;

    Mode_t mode = CODE;

    int exceeding_boundary_error = 0;

    while (expression_index < expression_count) {

        //log_msg(LP_DEBUG, "byte_index: $%.4x", byte_index);

        if (byte_index > SEGMENT_CODE_END) {
            if (!exceeding_boundary_error) {
                LOG_PRIORITY lp = (options & AO_ERROR_ON_CODE_SEGMENT_BREACH) ? LP_ERROR : LP_WARNING;
                log_msg(lp, "Parsing expressions: Binary exceeds memory boundary of 0x0000 - 0x%.4X (current index: 0x%.4X) [%s:%d]", SEGMENT_CODE_END, byte_index, __FILE__, __LINE__);
                if (options & AO_ERROR_ON_CODE_SEGMENT_BREACH) {
                    // abort
                    #ifdef STACKTRACE_SAFEGUARD
                        stacktrace_print();
                        stacktrace_free();
                    #endif
                    return NULL;
                }
                if (options & AO_PAD_SEGMENT_BREACH_WITH_ZERO) {
                    log_msg(LP_INFO, "Regarding the warning above: The code segment will be padded with zeros instead, cutting part of the code off");
                } else {
                    log_msg(LP_WARNING, "Regarding the warning above: The data will spill into the segments outside the designated code segment");
                }
            }
            exceeding_boundary_error = 1;
            if (options & AO_PAD_SEGMENT_BREACH_WITH_ZERO) {
                // simply stop, the rest will be zeros instead
                // BUT WAIT: What if we do an address jump later to a legal region?? We cant just break!
                //break;
            }
            // else, do nothing. 
        }

        // check for const 
        if (instruction_index >= allocated_instructions) {
            allocated_instructions *= 2;
            instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
            if (!instruction) exit(1);
        }

        if (mode == CODE) {
            instruction[instruction_index].expression[0] = expression[expression_index];
            instruction[instruction_index].expression_count = 1;
            instruction[instruction_index].is_address = 0;
            instruction[instruction_index].is_raw_data = 0;
            instruction[instruction_index].no_cache = 0;
            instruction[instruction_index].instruction = 0;
            instruction[instruction_index].address = 0;

            // verify its an instruction
            if (expression[expression_index].type != EXPR_INSTRUCTION) {
                // checking if its maybe a label instead
                if (expression[expression_index].type == EXPR_IMMEDIATE && expression[expression_index].tokens[0].type == TT_LABEL) {
                    
                    strcpy(jump_label[jump_label_index].name, expression[expression_index].tokens[0].raw);
                    int address = 0;

                    int instruction_index_since_last_address_change = instruction_index;
                    while (instruction_index_since_last_address_change > 0 && 
                        (!instruction[instruction_index_since_last_address_change].is_address || instruction[instruction_index_since_last_address_change].expression[0].type == EXPR_PAD)) {
                        instruction_index_since_last_address_change --;
                    }
                    if (instruction[instruction_index_since_last_address_change].is_address) {
                            address = instruction[instruction_index_since_last_address_change].address - 2;
                            if (segment && segment_count) {
                                // Allocate or reallocate the segment buffer
                                uint16_t* new_segment = realloc(*segment, sizeof(uint16_t) * (*segment_count + 1));
                                if (!new_segment) {
                                    log_msg(LP_ERROR, "Parsing expressions: Memory allocation for segment failed [%s:%d]", __FILE__, __LINE__);
                                    exit(1);
                                }
                                *segment = new_segment;
                                (*segment)[*segment_count] = instruction[instruction_index_since_last_address_change].address;
                                (*segment_count)++;
                        }
                    }

                    for (int i = instruction_index_since_last_address_change; i < instruction_index; i++) {
                        if (instruction[i].expression[0].type == EXPR_PAD) {
                            uint16_t pad = parse_immediate(instruction[i].expression[0].tokens[1].raw);
                            address = ((address - 1) & ~(pad - 1)) + pad;
                            continue;
                        }
                        if (instruction[i].expression[0].type == EXPR_SEGMENT_CODE || 
                            instruction[i].expression[0].type == EXPR_SEGMENT_DATA ||
                            instruction[i].expression[0].tokens[0].type == TT_LABEL) {
                            continue;
                        } 
                        address += instruction[i].argument_bytes + 2;

                        if (instruction[i].instruction == (CPU_INSTRUCTION_MNEMONIC_t) -1 || instruction[i].instruction == NOP) {
                            continue;
                        }
                        if (instruction_encoding[instruction[i].instruction].argument_count == 0) {
                            address -= 1;
                        }
                        address += instruction[i].instruction / 0x80;   // account for instruction extension
                    }
                    jump_label[jump_label_index].value = address;
                    //log_msg(LP_INFO, "Parsing expressions: Added label \"%s\" with current value %d", jump_label[jump_label_index].name, jump_label[jump_label_index].value);
                    jump_label_index ++;
                    if (jump_label_index >= MAX_LABELS) {
                        log_msg(LP_ERROR, "Parsing expressions: Label count is over the maximum limit (%d) [%s:%d]", MAX_LABELS, __FILE__, __LINE__);
                        exit(1);
                    }
                    instruction_index ++;
                    expression_index ++;
                    continue;
                } else if (expression[expression_index].type == EXPR_ADDRESS) {
                    instruction[instruction_index].is_address = 1;

                    char* string_value = expression[expression_index].tokens[1].raw;
                    //printf("EXPR_ADDRESS: %s\n", string_value);
                    int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                    instruction[instruction_index].address = value;
                    byte_index = value;

                    //log_msg(LP_INFO, "Parsing expressions: Added address jump to %.4x in code segment", value);
                    
                    instruction_index ++;

                    while (instruction_index >= allocated_instructions) {
                        allocated_instructions *= 2;
                        instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                        //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                    }
                    
                    expression_index ++;
                    continue;
                } else if (expression[expression_index].type == EXPR_PAD) {
                    instruction[instruction_index].is_address = 1;

                    char* string_value = expression[expression_index].tokens[1].raw;
                    int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);

                    instruction[instruction_index].address = value;

                    //log_msg(LP_INFO, "Parsing expressions: Added address jump to %.4x", value);
                    
                    instruction_index ++;

                    while (instruction_index >= allocated_instructions) {
                        allocated_instructions *= 2;
                        instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                        //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                    }
                    
                    expression_index ++;
                    continue;
                } else if (expression[expression_index].type == EXPR_STORE_ADDRESS) {
                    instruction[instruction_index].is_address = 1;
                    
                    instruction_index ++;

                    while (instruction_index >= allocated_instructions) {
                        allocated_instructions *= 2;
                        instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                        //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                    }
                    
                    expression_index ++;
                    continue;
                } else if (expression[expression_index].type == EXPR_RESTORE_ADDRESS) {
                    instruction[instruction_index].is_address = 1;

                    instruction_index ++;

                    while (instruction_index >= allocated_instructions) {
                        allocated_instructions *= 2;
                        instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                        //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                    }
                    
                    expression_index ++;
                    continue;
                } else if (expression[expression_index].type == EXPR_RESERVE) {
                    instruction[instruction_index].is_address = 1;

                    char* string_value = expression[expression_index].tokens[1].raw;
                    //printf("EXPR_RESERVE: %s\n", string_value);
                    int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                    instruction[instruction_index].address = byte_index + value;

                    byte_index += value;

                    //log_msg(LP_INFO, "Parsing expressions: Added address jump to %.4x", value);
                    
                    instruction_index ++;

                    while (instruction_index >= allocated_instructions) {
                        allocated_instructions *= 2;
                        instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                        //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                    }
                    
                    expression_index ++;
                    continue;
                } else if (expression[expression_index].type == EXPR_SEGMENT_DATA) {
                    instruction_index ++;
                    mode = DATA;
                    expression_index ++;
                    continue;
                } else if (expression[expression_index].type == EXPR_SEGMENT_CODE) {
                    instruction_index ++;
                    expression_index ++;
                    continue;
                } else if (expression[expression_index].type == EXPR_SECTION_START_NOCACHE) {
                    instruction_index ++;
                    expression_index ++;
                    if (nocache_section) {
                        log_msg(LP_WARNING, "Parsing expressions: .start_nocache is already set. Setting it twice does nothing [%s:%d]", __FILE__, __LINE__);
                    }
                    nocache_section = 1;
                    continue;
                } else if (expression[expression_index].type == EXPR_SECTION_END_NOCACHE) {
                    instruction_index ++;
                    expression_index ++;
                    if (!nocache_section) {
                        log_msg(LP_WARNING, "Parsing expressions: .start_nocache is already unset. Unsetting it twice does nothing [%s:%d]", __FILE__, __LINE__);
                    }
                    nocache_section = 0;
                    continue;
                } else if (expression[expression_index].type == EXPR_INCBIN) {
                    log_msg(LP_ERROR, "Parsing expressions: .incbin may only be used within .data segments, not inside .code segments [%s:%d]", __FILE__, __LINE__);
                    #ifdef STACKTRACE_SAFEGUARD
                        stacktrace_print();
                        stacktrace_free();
                    #endif
                    return NULL;
                } else if (expression[expression_index].type == EXPR_DEREF_LABEL) {
                    log_msg(LP_ERROR, "Parsing expressions: label dereferences may only be used within .data segments, not inside .code segments [%s:%d]", __FILE__, __LINE__);
                    #ifdef STACKTRACE_SAFEGUARD
                        stacktrace_print();
                        stacktrace_free();
                    #endif
                    return NULL;
                } else if (expression[expression_index].type == EXPR_DATA) {
                    log_msg(LP_ERROR, "Parsing expressions: data may only be defined within .data segments, not inside .code segments [%s:%d]", __FILE__, __LINE__);
                    #ifdef STACKTRACE_SAFEGUARD
                        stacktrace_print();
                        stacktrace_free();
                    #endif
                    return NULL;
                } else {
                    log_msg(LP_ERROR, "Parsing expressions: Expected an INSTRUCTION or a LABEL, got \"%s\" instead [%s:%d]", expression_type_string[expression[expression_index].type], __FILE__, __LINE__);
                    #ifdef STACKTRACE_SAFEGUARD
                        stacktrace_print();
                        stacktrace_free();
                    #endif
                    return NULL;
                }
            }

            // 1. identify instruction
            int found = 0;
            for (int i = 0; i < INSTRUCTION_COUNT; i++) {
                //printf("%s vs %s : %d\n", expression[expression_index].tokens[0].raw, instruction_encoding[i].instruction_string, strcmp(expression[expression_index].tokens[0].raw, instruction_encoding[i].instruction_string));
                if (instruction_encoding[i].instruction_string[0] == '\0') {    // can be savely assumed to be '\0' for undefined mnemonics, thanks to C99. 
                    continue;
                }
                if (strcmp(expression[expression_index].tokens[0].raw, instruction_encoding[i].instruction_string) == 0) {
                    instruction[instruction_index].instruction = i;
                    found = 1;
                    break;
                }
            }

            if (!found) {
                log_msg(LP_ERROR, "Parsing expressions: Unknown instruction \"%s\" [%s:%d]", expression[expression_index].tokens[0].raw, __FILE__, __LINE__);
                #ifdef STACKTRACE_SAFEGUARD
                    stacktrace_print();
                    stacktrace_free();
                #endif
                return NULL;
            }

            // Do a check for no-cache modifier, or nocache section active
            if ((expression[expression_index].token_count > 1 && expression[expression_index].tokens[1].type == TT_NOCACHE) || nocache_section) {
                    instruction[instruction_index].no_cache = 1;
            }

            // Do a check for no-no-cache modifier, during active nocache section
            if ((expression[expression_index].token_count > 1 && expression[expression_index].tokens[1].type == TT_NONOCACHE) && nocache_section) {
                    instruction[instruction_index].no_cache = 0;
            }

            // 2. get instruction argument count
            int argument_count = instruction_encoding[instruction[instruction_index].instruction].argument_count;
            //log_msg(LP_INFO, "Parsing expressions: instruction \"%s\" takes %d arguments", cpu_instruction_string[instruction[instruction_index].instruction], argument_count);
            expression_index ++;

            // 3. identify adm's
            instruction[instruction_index].admx = ADMX_NONE;
            instruction[instruction_index].admr = ADMR_NONE;
            int admr_expression_index = expression_index;
            if (argument_count == 2 || instruction_encoding[instruction[instruction_index].instruction].single_operant_writeback) {
                
                instruction[instruction_index].expression[instruction[instruction_index].expression_count] = expression[expression_index];
                instruction[instruction_index].expression_count ++;

                CPU_REDUCED_ADDRESSING_MODE_t admr = -1;
                switch (expression[expression_index].type) {
                    case EXPR_INDIRECT_REGISTER:
                        {
                            char* register_string = expression[expression_index].tokens[1].raw;
                            if (register_string[0] == 'r') {
                                if (register_string[1] == '0') {
                                    admr = ADMR_IND_R0;
                                }
                            }
                        }
                        break;
                    case EXPR_INDIRECT_IMMEDIATE:
                        admr = ADMR_IND16;
                        break;
                    
                    case EXPR_IMMEDIATE: // cant be immediate, so it must have been the placeholder '_'
                        log_msg(LP_WARNING, "Assembler: Implicitly treating garbage arguments as raw data (Immediate cannot be writeback address in single operand admr) [%s:%d]", __FILE__, __LINE__);
                        admr = ADMR_NONE;
                        break;

                    case EXPR_REGISTER:
                    {
                        char* register_string = expression[expression_index].tokens[0].raw;
                        if (register_string[0] == 'r') {
                            if (register_string[1] == '0') {
                                admr = ADMR_R0;
                            } else if (register_string[1] == '1') {
                                admr = ADMR_R1;
                            } else if (register_string[1] == '2') {
                                admr = ADMR_R2;
                            } else if (register_string[1] == '3') {
                                admr = ADMR_R3;
                            }
                        } else if (register_string[0] == 's' && register_string[1] == 'p') {
                            admr = ADMR_SP;
                        }
                        break;
                    }

                    default:
                        log_msg(LP_ERROR, "Assembler: Parsing expressions: Unknown admr \"%s\" [%s:%d]", expression_type_string[expression[expression_index].type], __FILE__, __LINE__);
                        break;
                }
                if ((int) admr == -1) {
                    log_msg(LP_ERROR, "Assembler: Parsing expressions: admr is invalid! \"%s\" [%s:%d]", expression[expression_index].tokens[0].raw, __FILE__, __LINE__);
                    log_msg_inline(LP_INFO, "line: ");
                    for (int t = 0; t < expression[expression_index - 1].token_count; t++) {
                        printf("%s ", expression[expression_index - 1].tokens[t].raw);
                    }
                    for (int t = 0; t < expression[expression_index].token_count; t++) {
                        printf("%s ", expression[expression_index].tokens[t].raw);
                    }
                    printf("...\n");
                    #ifdef STACKTRACE_SAFEGUARD
                        stacktrace_print();
                        stacktrace_free();
                    #endif
                    return NULL;
                    //exit(1);
                }
                instruction[instruction_index].admr = admr;
                expression_index ++;
            }

            int admx_expression_index = expression_index;
            if (argument_count >= 1 && !instruction_encoding[instruction[instruction_index].instruction].single_operant_writeback) {

                instruction[instruction_index].expression[instruction[instruction_index].expression_count] = expression[expression_index];
                instruction[instruction_index].expression_count ++;

                CPU_EXTENDED_ADDRESSING_MODE_t admx = -1;
                switch (expression[expression_index].type) {
                    case EXPR_INDIRECT_REGISTER:
                        {
                            char* register_string = expression[expression_index].tokens[1].raw;
                            if (register_string[0] == 'r') {
                                if (register_string[1] == '0') {
                                    admx = ADMX_IND_R0;
                                } else if (register_string[1] == '1') {
                                    admx = ADMX_IND_R1;
                                } else if (register_string[1] == '2') {
                                    admx = ADMX_IND_R2;
                                } else if (register_string[1] == '3') {
                                    admx = ADMX_IND_R3;
                                }
                            } else if (register_string[0] == 's' && register_string[1] == 'p') {
                                admx = ADMX_IND_SP;
                            } else if (register_string[0] == 'p' && register_string[1] == 'c') {
                                admx = ADMX_IND_PC;
                            }
                        }
                        break;
                    
                    case EXPR_INDIRECT_REGISTER_OFFSET:
                        {
                            char* register_string = expression[expression_index].tokens[3].raw;
                            if (register_string[0] == 'r') {
                                if (register_string[1] == '0') {
                                    admx = ADMX_IND_R0_OFFSET16;
                                } else if (register_string[1] == '1') {
                                    admx = ADMX_IND_R1_OFFSET16;
                                } else if (register_string[1] == '2') {
                                    admx = ADMX_IND_R2_OFFSET16;
                                } else if (register_string[1] == '3') {
                                    admx = ADMX_IND_R3_OFFSET16;
                                }
                            } else if (register_string[0] == 's' && register_string[1] == 'p') {
                                admx = ADMX_IND_SP_OFFSET16;
                            } else if (register_string[0] == 'p' && register_string[1] == 'c') {
                                admx = ADMX_IND_PC_OFFSET16;
                            }
                        }
                        break;
                    
                    case EXPR_INDIRECT_SCALE_OFFSET:
                        {
                            char* register_string = expression[expression_index].tokens[5].raw;
                            if (register_string[0] == 'r') {
                                if (register_string[1] == '0') {
                                    admx = ADMX_IND16_SCALED8_R0_OFFSET;
                                } else if (register_string[1] == '1') {
                                    admx = ADMX_IND16_SCALED8_R1_OFFSET;
                                } else if (register_string[1] == '2') {
                                    admx = ADMX_IND16_SCALED8_R2_OFFSET;
                                } else if (register_string[1] == '3') {
                                    admx = ADMX_IND16_SCALED8_R3_OFFSET;
                                }
                            } else if (register_string[0] == 's' && register_string[1] == 'p') {
                                admx = ADMX_IND16_SCALED8_SP_OFFSET;
                            } else if (register_string[0] == 'p' && register_string[1] == 'c') {
                                admx = ADMX_IND16_SCALED8_PC_OFFSET;
                            }
                        }
                        break;

                    case EXPR_IMMEDIATE:
                        {
                            if (expression[expression_index].tokens[0].raw[0] == '_') {
                                log_msg(LP_WARNING, "Assembler: Implicitly treating garbage arguments as raw data ('_' Token found) [%s:%d]", __FILE__, __LINE__);
                                admx = ADMX_NONE;
                            } else {
                                admx = ADMX_IMM16;
                            }
                        }
                        break;
                    
                    case EXPR_REGISTER:
                        {
                            char* register_string = expression[expression_index].tokens[0].raw;
                            if (register_string[0] == 'r') {
                                if (register_string[1] == '0') {
                                    admx = ADMX_R0;
                                } else if (register_string[1] == '1') {
                                    admx = ADMX_R1;
                                } else if (register_string[1] == '2') {
                                    admx = ADMX_R2;
                                } else if (register_string[1] == '3') {
                                    admx = ADMX_R3;
                                }
                            } else if (register_string[0] == 's' && register_string[1] == 'p') {
                                admx = ADMX_SP;
                            } else if (register_string[0] == 'p' && register_string[1] == 'c') {
                                admx = ADMX_PC;
                            }
                        }
                        break;
                    
                    case EXPR_INDIRECT_IMMEDIATE:
                        admx = ADMX_IND16;
                        break;

                    default:
                        log_msg(LP_ERROR, "Parsing expressions: Unknown admx \"%s\" [%s:%d]", expression_type_string[expression[expression_index].type], __FILE__, __LINE__);
                        log_msg(LP_INFO, "Parsing expressions: Here is a breakdown of all the expressions:");
                        for (int i = ((expression_index - 8 > 0) ? (expression_index - 8) : 0); i < ((expression_index + 8 < expression_count) ? (expression_index + 8) : expression_count); i++) {
                            log_msg_inline(LP_INFO, "Parsing expressions: Expression %d :: \"%s\", {", i + 1, expression_type_string[expression[i].type]);
                            for (int j = 0; j < expression[i].token_count; j++) {
                                printf("%s", expression[i].tokens[j].raw);
                                if (j < expression[i].token_count - 1) {printf(", ");}
                            } printf("}\n");
                            if (i == expression_index) {
                                log_msg(LP_NOTICE, "Parsing expressions: ^^^ The sequence of tokens, starting with the upper one, is unknown ^^^");
                            }
                        }
                        break;
                }
                if ((int) admx == -1) {
                    log_msg(LP_ERROR, "Parsing expressions: admx is invalid! [%s:%d]", __FILE__, __LINE__);
                    exit(1);
                }
                instruction[instruction_index].admx = admx;
                expression_index ++;
            }

            //printf("admr: %s, admx: %s\n", cpu_reduced_addressing_mode_string[instruction[instruction_index].admr], cpu_extended_addressing_mode_string[instruction[instruction_index].admx]);
            
            // 4. extract arguments
            // first arguments from admx, then admr!
            int argument_bytes_used = 0;
            switch (instruction[instruction_index].admx) {
                case ADMX_R0:
                case ADMX_R1:
                case ADMX_R2:
                case ADMX_R3:
                case ADMX_SP:
                case ADMX_PC:
                case ADMX_IND_R0:
                case ADMX_IND_R1:
                case ADMX_IND_R2:
                case ADMX_IND_R3:
                case ADMX_IND_SP:
                case ADMX_IND_PC:
                case ADMX_NONE:
                    break;

                case ADMX_IND_R0_OFFSET16:
                case ADMX_IND_R1_OFFSET16:
                case ADMX_IND_R2_OFFSET16:
                case ADMX_IND_R3_OFFSET16:
                case ADMX_IND_SP_OFFSET16:
                case ADMX_IND_PC_OFFSET16:
                    {
                        char* string_base = expression[admx_expression_index].tokens[1].raw;
                        int value_base = parse_immediate(string_base); //(int) strtol(&string_base[1], NULL, 16);
                        if (value_base > 0xffff) {
                            log_msg(LP_WARNING, "Parsing expressions: Offset in indirect register offset addressing mode will be truncated! [0x%.4x -> 0x%.4x] [%s:%d]", value_base, value_base & 0xffff, __FILE__, __LINE__);
                        }
                        instruction[instruction_index].arguments[0] = value_base & 0xff;
                        instruction[instruction_index].arguments[1] = (value_base >> 8) & 0xff;
                        argument_bytes_used = 2;
                    }
                    break;

                case ADMX_IND16_SCALED8_R0_OFFSET:
                case ADMX_IND16_SCALED8_R1_OFFSET:
                case ADMX_IND16_SCALED8_R2_OFFSET:
                case ADMX_IND16_SCALED8_R3_OFFSET:
                case ADMX_IND16_SCALED8_SP_OFFSET:
                case ADMX_IND16_SCALED8_PC_OFFSET:
                    {
                        char* string_base = expression[admx_expression_index].tokens[1].raw;
                        char* string_scale = expression[admx_expression_index].tokens[3].raw;
                        int value_base = parse_immediate(string_base); //(int) strtol(&string_base[1], NULL, 16);
                        if (value_base > 0xffff) {
                            log_msg(LP_WARNING, "Parsing expressions: Scaling in indirect scaled register addressing mode will be truncated! [0x%.4x -> 0x%.4x] [%s:%d]", value_base, value_base & 0xffff, __FILE__, __LINE__);
                        }
                        int value_scale = parse_immediate(string_scale); //(int) strtol(&string_scale[1], NULL, 16);
                        if (value_scale > 0xff) {
                            log_msg(LP_WARNING, "Parsing expressions: Scaling in indirect scaled register addressing mode will be truncated! [0x%.4x -> 0x%.2x] [%s:%d]", value_scale, value_scale & 0x00ff, __FILE__, __LINE__);
                        } 
                        instruction[instruction_index].arguments[0] = value_base & 0xff;
                        instruction[instruction_index].arguments[1] = (value_base >> 8) & 0xff;
                        instruction[instruction_index].arguments[2] = value_scale;
                        argument_bytes_used = 3;
                    }
                    break;

                case ADMX_IMM16:
                    {
                        if (expression[admx_expression_index].token_count > 1) {
                            char* string_value = expression[admx_expression_index].tokens[2].raw;
                            //printf("%s\n", string_value);
                            int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                            if (value > 0xffff || -value > 0xffff) {
                                log_msg(LP_WARNING, "Parsing expressions: Immediate value will be truncated! [0x%.4x -> 0x%.4x] [%s:%d]", value, value & 0xffff, __FILE__, __LINE__);
                            }
                            instruction[instruction_index].arguments[0] = value & 0xff;
                            instruction[instruction_index].arguments[1] = (value >> 8) & 0xff;
                            argument_bytes_used = 2;
                        } else {
                            char* string_value = expression[admx_expression_index].tokens[0].raw;
                            //printf("%s\n", string_value);
                            int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                            if (value > 0xffff || -value > 0xffff) {
                                log_msg(LP_WARNING, "Parsing expressions: Immediate value will be truncated! [0x%.4x -> 0x%.4x] [%s:%d]", value, value & 0xffff, __FILE__, __LINE__);
                            }
                            instruction[instruction_index].arguments[0] = value & 0xff;
                            instruction[instruction_index].arguments[1] = (value >> 8) & 0xff;
                            argument_bytes_used = 2;
                        }
                    }
                    break;

                case ADMX_IND16:
                    {
                        
                        if (expression[admx_expression_index].token_count > 3) {
                            char* string_value = expression[admx_expression_index].tokens[3].raw;
                            int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                            if (value > 0xffff || -value > 0xffff) {
                                log_msg(LP_WARNING, "Parsing expressions: Indirect Addressing value will be truncated! [0x%.4x -> 0x%.4x] [%s:%d]", value, value & 0xffff, __FILE__, __LINE__);
                            }
                            instruction[instruction_index].arguments[0] = value & 0xff;
                            instruction[instruction_index].arguments[1] = (value >> 8) & 0xff;
                            argument_bytes_used = 2;
                        } else {
                            char* string_value = expression[admx_expression_index].tokens[1].raw;
                            int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                            if (value > 0xffff || -value > 0xffff) {
                                log_msg(LP_WARNING, "Parsing expressions: Indirect Addressing value will be truncated! [0x%.4x -> 0x%.4x] [%s:%d]", value, value & 0xffff, __FILE__, __LINE__);
                            }
                            instruction[instruction_index].arguments[0] = value & 0xff;
                            instruction[instruction_index].arguments[1] = (value >> 8) & 0xff;
                            argument_bytes_used = 2;
                        }
                    }
                    break;

                default:
                    log_msg(LP_ERROR, "Parsing expressions: Unhandled admx: \"%s\" [%s:%d]", cpu_extended_addressing_mode_string[instruction[instruction_index].admx], __FILE__, __LINE__);
                    break;
            }

            switch (instruction[instruction_index].admr) {
                case ADMR_R0:
                case ADMR_R1:
                case ADMR_R2:
                case ADMR_R3:
                case ADMR_SP:
                case ADMR_IND_R0:
                case ADMR_NONE:
                    break;
                
                case ADMR_IND16:
                    {
                        if (expression[admr_expression_index].token_count > 3) {
                            char* string_value = expression[admr_expression_index].tokens[3].raw;
                            int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                            if (value > 0xffff) {
                                log_msg(LP_WARNING, "Parsing expressions: Indirect Addressing will be truncated! [0x%.4x -> 0x%.4x] [%s:%d]", value, value & 0xffff, __FILE__, __LINE__);
                            }
                            instruction[instruction_index].arguments[argument_bytes_used + 0] = value & 0xff;
                            instruction[instruction_index].arguments[argument_bytes_used + 1] = (value >> 8) & 0xff;
                            argument_bytes_used += 2;
                        } else {
                            char* string_value = expression[admr_expression_index].tokens[1].raw;
                            int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                            if (value > 0xffff) {
                                log_msg(LP_WARNING, "Parsing expressions: Indirect Addressing will be truncated! [0x%.4x -> 0x%.4x] [%s:%d]", value, value & 0xffff, __FILE__, __LINE__);
                            }
                            instruction[instruction_index].arguments[argument_bytes_used + 0] = value & 0xff;
                            instruction[instruction_index].arguments[argument_bytes_used + 1] = (value >> 8) & 0xff;
                            argument_bytes_used += 2;
                        }
                    }
                    break;

                default:
                    log_msg(LP_ERROR, "Parsing expressions: Unhandled admr: \"%d\" [%s:%d]", instruction[instruction_index].admr, __FILE__, __LINE__);
                    break;
            }
            instruction[instruction_index].argument_bytes = argument_bytes_used;
            instruction[instruction_index].address = byte_index;

            byte_index += 2 + argument_bytes_used;
            if (instruction_encoding[instruction[instruction_index].instruction].argument_count == 0) {
                // compensate for one-byte instructions
                byte_index -= 1;
            }

            instruction_index ++;

            while (instruction_index >= allocated_instructions) {
                allocated_instructions *= 2;
                instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
            }

        } else if (mode == DATA) {  // |||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||||

            instruction[instruction_index].expression[0] = expression[expression_index];
            instruction[instruction_index].expression_count = 1;
            instruction[instruction_index].is_address = 0;
            instruction[instruction_index].is_raw_data = 1;
            instruction[instruction_index].byte_aligned = 1;

            if (expression[expression_index].tokens[0].type == TT_LABEL) {

                strcpy(jump_label[jump_label_index].name, expression[expression_index].tokens[0].raw);
                int address = 0;
                
                int instruction_index_since_last_address_change = instruction_index;
                while (instruction_index_since_last_address_change > 0 && 
                    (!instruction[instruction_index_since_last_address_change].is_address || instruction[instruction_index_since_last_address_change].expression[0].type == EXPR_PAD)) {
                    instruction_index_since_last_address_change --;
                }
                if (instruction[instruction_index_since_last_address_change].is_address) {
                    address = instruction[instruction_index_since_last_address_change].address - 2 + (instruction_encoding[instruction_index_since_last_address_change].argument_count == 0);
                    //if (address < 0) address = 0;
                    if (segment && segment_count) {
                        // Allocate or reallocate the segment buffer
                        uint16_t* new_segment = realloc(*segment, sizeof(uint16_t) * (*segment_count + 1));
                        if (!new_segment) {
                            log_msg(LP_ERROR, "Assemler: Memory allocation for segment failed [%s:%d]", __FILE__, __LINE__);
                            exit(1);
                        }
                        *segment = new_segment;
                        (*segment)[*segment_count] = instruction[instruction_index_since_last_address_change].address;
                        (*segment_count)++;
                    }
                }

                for (int i = instruction_index_since_last_address_change; i < instruction_index; i++) {
                    if (instruction[i].is_address) {
                        address += 2; 
                        continue;
                    }
                    if (instruction[i].expression[0].type == EXPR_PAD) {
                        uint16_t pad = parse_immediate(instruction[i].expression[0].tokens[1].raw);
                        address = ((address - 1) & ~(pad - 1)) + pad;
                        continue;
                    }
                    if (instruction[i].expression[0].type == EXPR_SEGMENT_CODE || 
                        instruction[i].expression[0].type == EXPR_SEGMENT_DATA ||
                        instruction[i].expression[0].tokens[0].type == TT_LABEL) {
                        continue;
                    }
                    if (instruction[i].expression[0].type == EXPR_DATA) {
                        if (instruction[i].expression[0].tokens[0].type == TT_DW) {
                            //log_msg(LP_DEBUG, "address adjusted by data 2b: %.4x", instruction[i].expression[0].tokens[0].raw, address);
                            address += 2;
                        } else if (instruction[i].expression[0].tokens[0].type == TT_DB) {
                            //log_msg(LP_DEBUG, "address adjusted by data 1b: %.4x", instruction[i].expression[0].tokens[0].raw, address);
                            address += 1;
                        } else {
                            log_msg(LP_ERROR, "Unknown data define width [%s:%d]", __FILE__, __LINE__);
                        }
                        continue;
                    }
                    if (instruction[i].expression[0].type == EXPR_DEREF_LABEL) {
                        address += 2;
                        continue;
                    }
                    address += instruction[i].argument_bytes + 2 - (instruction_encoding[instruction[i].instruction].argument_count == 0);
                    address += instruction[i].instruction / 0x80;   // account for instruction extension
                    // above was adjusted for the case of 1-byte encoded instructions
                    //log_msg(LP_DEBUG, "address adjusted by instruction (%s) increase of (%d) width: %.4x", instruction[i].expression[0].tokens[0].raw, instruction[i].argument_bytes + 2 - (instruction_encoding[instruction[i].instruction].argument_count == 0), address);
                    byte_index = address;
                }
                jump_label[jump_label_index].value = address;
                //log_msg(LP_INFO, "Parsing expressions: Added label \"%s\" with current value %.4x", jump_label[jump_label_index].name, jump_label[jump_label_index].value);
                jump_label_index ++;
                if (jump_label_index >= MAX_LABELS) {
                    log_msg(LP_ERROR, "Parsing expressions: Label count is over the maximum limit (%d) [%s:%d]", MAX_LABELS, __FILE__, __LINE__);
                    exit(1);
                }
                
                expression_index ++;
                instruction_index ++;
                continue;
            } else if (expression[expression_index].type == EXPR_SEGMENT_CODE) {
                instruction_index ++;
                mode = CODE;
                expression_index += 1;
                continue;
            } else if (expression[expression_index].type == EXPR_DATA) {
                char* string_value = expression[expression_index].tokens[1].raw;
                int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                if (expression[expression_index].tokens[0].type == TT_DW) {
                    instruction[instruction_index].raw_data = value;
                    instruction[instruction_index].data_size_in_bytes = 2;
                    byte_index += 2;
                } else if (expression[expression_index].tokens[0].type == TT_DB) {
                    if (value > 0x00ff) {
                        log_msg(LP_ERROR, "Parsing expression: Byte definition has value greater than 0xff ($%X) [%s:%d]", value, __FILE__, __LINE__);
                        #ifdef STACKTRACE_SAFEGUARD
                            stacktrace_print();
                            stacktrace_free();
                        #endif
                        return NULL;
                    }
                    instruction[instruction_index].raw_data = value;
                    instruction[instruction_index].data_size_in_bytes = 1;
                    byte_index += 1;
                }
            } else if (expression[expression_index].type == EXPR_SEGMENT_DATA) {
                instruction_index ++;
                expression_index ++;
                continue;
            } else if (expression[expression_index].type == EXPR_ADDRESS) {
                instruction[instruction_index].is_address = 1;

                char* string_value = expression[expression_index].tokens[1].raw;
                //printf("%s\n", string_value);
                int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                instruction[instruction_index].address = value;
                byte_index = value;

                //log_msg(LP_INFO, "Parsing expressions: Added address jump to %.4x in data segment", value);
                
                instruction_index ++;

                while (instruction_index >= allocated_instructions) {
                    allocated_instructions *= 2;
                    instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                    //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                }
                
                expression_index ++;
                continue;
            } else if (expression[expression_index].type == EXPR_PAD) {
                instruction[instruction_index].is_address = 1;

                char* string_value = expression[expression_index].tokens[1].raw;
                int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);

                instruction[instruction_index].address = value;

                //log_msg(LP_INFO, "Parsing expressions: Added address jump to %.4x", value);
                
                instruction_index ++;

                while (instruction_index >= allocated_instructions) {
                    allocated_instructions *= 2;
                    instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                    //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                }
                
                expression_index ++;
                continue;
            } else if (expression[expression_index].type == EXPR_STORE_ADDRESS) {
                stashed_address = byte_index;
                instruction[instruction_index].address = byte_index;
                instruction[instruction_index].is_address = 1;
                
                instruction_index ++;

                while (instruction_index >= allocated_instructions) {
                    allocated_instructions *= 2;
                    instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                    //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                }
                
                expression_index ++;
                continue;
            } else if (expression[expression_index].type == EXPR_RESTORE_ADDRESS) {
                instruction[instruction_index].address = stashed_address;
                instruction[instruction_index].is_address = 1;

                instruction_index ++;

                while (instruction_index >= allocated_instructions) {
                    allocated_instructions *= 2;
                    instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                    //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                }
                
                expression_index ++;
                continue;
            } else if (expression[expression_index].type == EXPR_RESERVE) {
                instruction[instruction_index].is_address = 1;

                char* string_value = expression[expression_index].tokens[1].raw;
                //printf("%s\n", string_value);
                int value = parse_immediate(string_value); //(int) strtol(&string_value[1], NULL, 16);
                instruction[instruction_index].address = byte_index + (int16_t) value;
                byte_index += (int16_t) value;

                //log_msg(LP_INFO, "Parsing expressions: Added address jump to %.4x", value);
                
                instruction_index ++;

                while (instruction_index >= allocated_instructions) {
                    allocated_instructions *= 2;
                    instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                    //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                }
                
                expression_index ++;
                continue;
            } else if (expression[expression_index].type == EXPR_TEXT_DEFINITION) {
                char* string_value = expression[expression_index].tokens[1].raw;
                // TODO: free the expression raw?
                string_value[strlen(string_value) - 1] = '\0';  // this makes the output implicitly null terminated
                for (size_t i = 1; i < strlen(string_value); i++) {
                    instruction[instruction_index].expression_count = 1;
                    instruction[instruction_index].is_address = 0;
                    instruction[instruction_index].is_raw_data = 1;
                    instruction[instruction_index].byte_aligned = 1;

                    instruction[instruction_index].raw_data = string_value[i];
                    instruction[instruction_index].data_size_in_bytes = 1;

                    instruction[instruction_index].expression[0].type = EXPR_DATA;
                    instruction[instruction_index].expression[0].tokens[0].type = TT_DB;

                    instruction[instruction_index].expression[0].tokens[1].type = TT_IMMEDIATE;
                    snprintf(instruction[instruction_index].expression[0].tokens[1].raw, MAX_TOKEN_LENGTH, "$%.2X", string_value[i]);

                    instruction_index ++;
                    byte_index ++;

                    while (instruction_index >= allocated_instructions) {
                        allocated_instructions *= 2;
                        instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                        //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
                    }
                }
                expression_index ++;
                continue;
                //exit(1);
            } else if (expression[expression_index].type == EXPR_INCBIN) {
                instruction[instruction_index].expression[0] = expression[expression_index];
                instruction[instruction_index].expression_count = 1;
                instruction[instruction_index].address = byte_index;
                //char* filename = calloc(strlen(instruction[instruction_index].expression[0].tokens[1].raw) - 1, 1);
                //memcpy(filename, instruction[instruction_index].expression[0].tokens[1].raw + 1, strlen(instruction[instruction_index].expression[0].tokens[1].raw + 1));
                //filename[strlen(filename) - 1] = '\0';
                //byte_index += file_size(filename);
                //free(filename);
            } else if (expression[expression_index].type == EXPR_DEREF_LABEL) {

            } else if (expression[expression_index].type == EXPR_NONE) {

            } else {
                log_msg(LP_WARNING, "Parsing expression: Unknown expression type while in data segment \"%s\" [%s:%d]", expression_type_string[expression[expression_index].type], __FILE__, __LINE__);
                log_msg(LP_INFO, "Parsing expression: Will treat code as code from now on, but this could be unstable");
                mode = CODE;
                continue;
                //exit(1);
            }

            expression_index ++;
            instruction_index ++;

            while (instruction_index >= allocated_instructions) {
                allocated_instructions *= 2;
                instruction = realloc(instruction, sizeof(Instruction_t) * allocated_instructions);
                //log_msg(LP_INFO, "Reallocated instruction array to %d", allocated_instructions);
            }
        }
    }

    *instruction_count = instruction_index;
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return instruction;
}

Instruction_t* assembler_resolve_labels(Instruction_t* instruction, int instruction_count) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] Instruction_t* assembler_resolve_labels(Instruction_t* instruction=%p, int instruction_count=%d)", __FILE__, __LINE__, instruction, instruction_count);
    #endif
    if (!instruction) {
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_print();
            stacktrace_free();
        #endif
        return NULL;
    }
    for (int i = 0; i < instruction_count; i++) {
        int expression_count = instruction[i].expression_count;
        int argument_byte_index = 0;
        for (int exp = expression_count - 1; exp >= 0; exp --) {
            switch (instruction[i].expression[exp].type) {
                case EXPR_IMMEDIATE:
                    if ((int) instruction[i].instruction != -1 && (int) instruction[i].instruction < INSTRUCTION_COUNT && !instruction_encoding[instruction[i].instruction].is_relative_jump_instruction) {
                        // here the first two bytes are guaranteed to be the label destination
                        if (instruction[i].expression[exp].tokens[0].type == TT_LABEL) {
                            // find corresponding label
                            int corresponding_label_found = -1;
                            for (int j = 0; j < jump_label_index; j++) {
                                if (strcmp(instruction[i].expression[exp].tokens[0].raw, jump_label[j].name) == 0) {
                                    if (corresponding_label_found == -1) {
                                        corresponding_label_found = j;
                                    } else {
                                        log_msg(LP_WARNING, "Label \"%s\" is not unique (clashing indices %d vs %d) [%s:%d]", instruction[i].expression[exp].tokens[0].raw, j, corresponding_label_found, __FILE__, __LINE__);
                                        //exit(1);
                                        break;
                                    }
                                }
                            }
                            if (corresponding_label_found == -1) {
                                log_msg(LP_ERROR, "Solving label: Unable to find corresponding label: \"%s\" [%s:%d]", instruction[i].expression[exp].tokens[0].raw, __FILE__, __LINE__);
                                exit(1);
                                break;
                            }
                            //log_msg(LP_INFO, "Solving label: Resolving \"%s\" to value 0x%.4x", jump_label[corresponding_label_found].name, jump_label[corresponding_label_found].value);
                            if (instruction[i].expression[exp].token_count > 1) {
                                // here if expression has form [.label + imm]
                                instruction[i].arguments[argument_byte_index] += jump_label[corresponding_label_found].value & 0x00ff;
                                instruction[i].arguments[argument_byte_index + 1] += ((jump_label[corresponding_label_found].value & 0xff00) >> 8) + (instruction[i].arguments[argument_byte_index] >> 8);
                                instruction[i].arguments[argument_byte_index] &= 0x00ff;
                                argument_byte_index += 2;
                            } else {
                                instruction[i].arguments[argument_byte_index++] = jump_label[corresponding_label_found].value & 0x00ff;
                                instruction[i].arguments[argument_byte_index++] = (jump_label[corresponding_label_found].value & 0xff00) >> 8;
                            }
                        } else {
                            argument_byte_index += 2;
                        }
                        break;
                    } else {
                        // Immediate values are the only ones where we can directly calculate the relative equivalent address, otherwise it wouldnt work (i.e. for indirect accesses)
                        if (instruction[i].expression[exp].tokens[0].type == TT_LABEL) {
                            // find corresponding label
                            int corresponding_label_found = -1;
                            for (int j = 0; j < jump_label_index; j++) {
                                if (strcmp(instruction[i].expression[exp].tokens[0].raw, jump_label[j].name) == 0) {
                                    if (corresponding_label_found == -1) {
                                        corresponding_label_found = j;
                                    } else {
                                        log_msg(LP_ERROR, "Label \"%s\" is not unique [%s:%d]", instruction[i].expression[exp].tokens[0].raw, __FILE__, __LINE__);
                                        exit(1);
                                        break;
                                    }
                                }
                            }
                            if (corresponding_label_found == -1) {
                                log_msg(LP_ERROR, "Solving label: Unable to find corresponding label: \"%s\" [%s:%d]", instruction[i].expression[exp].tokens[0].raw, __FILE__, __LINE__);
                                exit(1);
                                break;
                            }
                            //log_msg(LP_INFO, "Solving label: Resolving \"%s\" to value 0x%.4x", jump_label[corresponding_label_found].name, (jump_label[corresponding_label_found].value - instruction[i].address - 4));
                            if (instruction[i].expression[exp].token_count > 1) {
                                // here if expression has form [.label + imm]
                                instruction[i].arguments[argument_byte_index] += (jump_label[corresponding_label_found].value - instruction[i].address) & 0x00ff;
                                instruction[i].arguments[argument_byte_index + 1] += (((jump_label[corresponding_label_found].value - instruction[i].address) & 0xff00) >> 8) + (instruction[i].arguments[argument_byte_index] >> 8);
                                instruction[i].arguments[argument_byte_index] &= 0x00ff;
                                argument_byte_index += 2;
                            } else {
                                instruction[i].arguments[argument_byte_index++] = (jump_label[corresponding_label_found].value - instruction[i].address - 4) & 0x00ff;
                                instruction[i].arguments[argument_byte_index++] = ((jump_label[corresponding_label_found].value - instruction[i].address - 4) & 0xff00) >> 8;
                            }
                            
                        } else {
                            argument_byte_index += 2;
                        }
                        break;
                    }
                
                case EXPR_INDIRECT_IMMEDIATE:
                    // here the second and third bytes are guaranteed to be the label destination
                    if (instruction[i].expression[exp].tokens[1].type == TT_LABEL) {
                        // find corresponding label
                        int corresponding_label_found = -1;
                        for (int j = 0; j < jump_label_index; j++) {
                            if (strcmp(instruction[i].expression[exp].tokens[1].raw, jump_label[j].name) == 0) {
                                corresponding_label_found = j;
                                break;
                            }
                        }
                        if (corresponding_label_found == -1) {
                            log_msg(LP_ERROR, "Solving label: Unable to find corresponding label: \"%s\" [%s:%d]", instruction[i].expression[exp].tokens[1].raw, __FILE__, __LINE__);
                            exit(1);
                            break;
                        }
                        //log_msg(LP_INFO, "Solving label: Resolving \"%s\" to value 0x%.4x", jump_label[corresponding_label_found].name, jump_label[corresponding_label_found].value);
                        if (instruction[i].expression[exp].token_count > 3) {
                            // here if expression has form [.label + imm]
                            instruction[i].arguments[argument_byte_index] += jump_label[corresponding_label_found].value & 0x00ff;
                            instruction[i].arguments[argument_byte_index + 1] += ((jump_label[corresponding_label_found].value & 0xff00) >> 8) + (instruction[i].arguments[argument_byte_index] >> 8);
                            instruction[i].arguments[argument_byte_index] &= 0x00ff;
                            argument_byte_index += 2;
                        } else {
                            instruction[i].arguments[argument_byte_index++] = jump_label[corresponding_label_found].value & 0x00ff;
                            instruction[i].arguments[argument_byte_index++] = (jump_label[corresponding_label_found].value & 0xff00) >> 8;
                        }
                    } else {
                        argument_byte_index += 2;
                    }
                    break;
                
                case EXPR_INDIRECT_REGISTER_OFFSET:
                    // here the first two arguments are guaranteed to be the label destination
                    if (instruction[i].expression[exp].tokens[1].type == TT_LABEL) {
                        // find corresponding label
                        int corresponding_label_found = -1;
                        for (int j = 0; j < jump_label_index; j++) {
                            if (strcmp(instruction[i].expression[exp].tokens[1].raw, jump_label[j].name) == 0) {
                                corresponding_label_found = j;
                                break;
                            }
                        }
                        if (corresponding_label_found == -1) {
                            log_msg(LP_ERROR, "Solving label: Unable to find corresponding label: \"%s\" [%s:%d]", instruction[i].expression[exp].tokens[1].raw, __FILE__, __LINE__);
                            exit(1);
                            break;
                        }
                        //log_msg(LP_INFO, "Solving label: Resolving \"%s\" to value 0x%.4x", jump_label[corresponding_label_found].name, jump_label[corresponding_label_found].value);
                        instruction[i].arguments[argument_byte_index++] = jump_label[corresponding_label_found].value & 0x00ff;
                        instruction[i].arguments[argument_byte_index++] = (jump_label[corresponding_label_found].value & 0xff00) >> 8;
                    } else {
                        argument_byte_index += 2;
                    }
                    break;
                
                case EXPR_INDIRECT_SCALE_OFFSET:
                    // here the first two arguments are guaranteed to be the label destination
                    if (instruction[i].expression[exp].tokens[1].type == TT_LABEL) {
                        // find corresponding label
                        int corresponding_label_found = -1;
                        for (int j = 0; j < jump_label_index; j++) {
                            if (strcmp(instruction[i].expression[exp].tokens[1].raw, jump_label[j].name) == 0) {
                                corresponding_label_found = j;
                                break;
                            }
                        }
                        if (corresponding_label_found == -1) {
                            log_msg(LP_ERROR, "Solving label: Unable to find corresponding label: \"%s\" [%s:%d]", instruction[i].expression[exp].tokens[1].raw, __FILE__, __LINE__);
                            exit(1);
                            break;
                        }
                        //log_msg(LP_INFO, "Solving label: Resolving \"%s\" to value 0x%.4x", jump_label[corresponding_label_found].name, jump_label[corresponding_label_found].value);
                        instruction[i].arguments[argument_byte_index++] = jump_label[corresponding_label_found].value & 0x00ff;
                        instruction[i].arguments[argument_byte_index++] = (jump_label[corresponding_label_found].value & 0xff00) >> 8;
                    } else {
                        argument_byte_index += 2;
                    }
                    if (instruction[i].expression[exp].tokens[3].type == TT_LABEL) {
                        // find corresponding label
                        int corresponding_label_found = -1;
                        for (int j = 0; j < jump_label_index; j++) {
                            if (strcmp(instruction[i].expression[exp].tokens[3].raw, jump_label[j].name) == 0) {
                                corresponding_label_found = j;
                                break;
                            }
                        }
                        if (corresponding_label_found == -1) {
                            log_msg(LP_ERROR, "Solving label: Unable to find corresponding label: \"%s\" [%s:%d]", instruction[i].expression[exp].tokens[3].raw, __FILE__, __LINE__);
                            exit(1);
                            break;
                        }
                        //log_msg(LP_INFO, "Solving label: Resolving \"%s\" to value 0x%.4x", jump_label[corresponding_label_found].name, jump_label[corresponding_label_found].value);
                        instruction[i].arguments[argument_byte_index++] = jump_label[corresponding_label_found].value & 0x00ff;
                        if (jump_label[corresponding_label_found].value > 0x00ff) {
                            log_msg(LP_WARNING, "Solving label: While resolving label, value for \"%s\" will be cutoff to 8 bits [%s:%d]", jump_label[corresponding_label_found].name, __FILE__, __LINE__);
                        }
                    } else {
                        argument_byte_index ++;
                    }
                    break;
                
                case EXPR_DEREF_LABEL: {
                    // find corresponding label
                    int corresponding_label_found = -1;
                    for (int j = 0; j < jump_label_index; j++) {
                        if (strcmp(instruction[i].expression[exp].tokens[1].raw, jump_label[j].name) == 0) {
                            if (corresponding_label_found == -1) {
                                corresponding_label_found = j;
                            } else {
                                log_msg(LP_ERROR, "Label \"%s\" is not unique [%s:%d]", instruction[i].expression[exp].tokens[1].raw, __FILE__, __LINE__);
                                exit(1);
                                break;
                            }
                        }
                    }
                    if (corresponding_label_found == -1) {
                        log_msg(LP_ERROR, "Solving label: Unable to find corresponding label: \"%s\" [%s:%d]", instruction[i].expression[exp].tokens[1].raw, __FILE__, __LINE__);
                        exit(1);
                        break;
                    }
                    instruction[i].raw_data = jump_label[corresponding_label_found].value;
                    break;
                }

                case EXPR_NONE:
                case EXPR_REGISTER:
                case EXPR_INSTRUCTION:
                case EXPR_INDIRECT_REGISTER:
                case EXPR_ADDRESS:
                case EXPR_STORE_ADDRESS:
                case EXPR_RESTORE_ADDRESS:
                case EXPR_PAD:
                case EXPR_SEGMENT_CODE:
                case EXPR_SEGMENT_DATA:
                case EXPR_RESERVE:
                case EXPR_INCBIN:
                case EXPR_TEXT_DEFINITION:
                case EXPR_SECTION_START_NOCACHE:
                case EXPR_SECTION_END_NOCACHE:
                case EXPR_DATA:
                // etc.
                    break;

                default:
                    log_msg(LP_WARNING, "Solving label: Non implemented label resolve for expression type %d at instruction index %d, expression index %d [%s:%d]", instruction[i].expression[exp].type, i, exp, __FILE__, __LINE__);
                    //exit(1);
                    break;
            }
        }
    }
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return instruction;
}

static int safe_write(uint8_t* bin, uint16_t index, uint8_t value, uint8_t* written, AssembleOption_t options) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] static int safe_write(uint8_t* bin=%p, uint16_t index=0x%.4x, uint8_t value=0x%.2x, uint8_t* written=%p, AssembleOption_t options=0o%o)", __FILE__, __LINE__, bin, index, value, written, options);
    #endif
    static int error_shown = 0;
    if (written[index]) {
        if (!error_shown) {
            LOG_PRIORITY lp = (options & AO_ERROR_ON_OVERLAP) ? LP_ERROR : LP_WARNING;
            log_msg(lp, "Parsing instruction: The inserted binary data is overlapping with existing code, likely due to missplaced \".address\" operations [%s:%d]", __FILE__, __LINE__);
            log_msg(LP_INFO, "Parsing instruciton: Overlap occured at address 0x%.4x", index);
            error_shown = 1;
        }
        if (options & AO_ERROR_ON_OVERLAP) {
            #ifdef STACKTRACE_SAFEGUARD
                stacktrace_print();
                stacktrace_free();
            #endif
            return 1;
        }
        if (options & AO_OVERWRITE_ON_OVERLAP) {
            bin[index] = value;
        }
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_free();
        #endif
        return 0;
    }
    if ((options & AO_PAD_SEGMENT_BREACH_WITH_ZERO) && index > SEGMENT_CODE_END) {
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_print();
            stacktrace_free();
        #endif
        return 1;
    }
    written[index] = 1;
    bin[index] = value;
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return 0;
}

uint8_t* assembler_parse_instruction(Instruction_t* instruction, int instruction_count, long* binary_size, AssembleOption_t options) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] uint8_t* assembler_parse_instruction(Instruction_t* instruction=%p, int instruction_count=%d, long* binary_size=%p, AssembleOption_t options=0o%o)", __FILE__, __LINE__, instruction, instruction_count, binary_size, options);
    #endif
    if (!instruction) {
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_print();
            stacktrace_free();
        #endif
        return NULL;
    }
    
    uint8_t* bin = calloc(0x10000, sizeof(uint8_t));
    uint8_t* written = calloc(0x10000, sizeof(uint8_t));
    uint16_t index = 0;
    int instruction_index = 0;
    int error = 0;

    //printf("instruction_count: %d\n", instruction_count);
    while (instruction_index < instruction_count) {
        //log_msg(LP_DEBUG, "%d/%d", instruction_index, instruction_count);
        //log_msg(LP_DEBUG, "%s %s", expression_type_string[instruction[instruction_index].expression[0].type], instruction[instruction_index].expression[0].tokens[0].raw);
        if (instruction[instruction_index].is_address) {
            //log_msg(LP_INFO, "Parsing instruction: Jumping in address from 0x%.4x to 0x%.4x", index, instruction[instruction_index].address);
            //log_msg(LP_DEBUG, "%s %s", expression_type_string[instruction[instruction_index].expression[0].type], instruction[instruction_index].expression[0].tokens[0].raw);
            switch (instruction[instruction_index].expression[0].type) {
                case EXPR_ADDRESS:
                    index = instruction[instruction_index].address;
                    break;
                
                case EXPR_PAD: {
                    uint16_t pad = instruction[instruction_index].address;
                    if (!(pad && (!(pad & (pad - 1))))) {
                        log_msg(LP_ERROR, ".pad is not a power of 2 [%s:%d]", __FILE__, __LINE__);
                        #ifdef STACKTRACE_SAFEGUARD
                            stacktrace_print();
                            stacktrace_free();
                        #endif
                        return NULL;
                    }
                    index = ((index - 1) & ~(pad - 1)) + pad;
                    break;
                }

                case EXPR_STORE_ADDRESS:
                    stashed_address = index;
                    stash_calls ++;
                    if (stash_calls > 1) {
                        log_msg(LP_WARNING, ".store_address was called before the last stored address was restored. Nested stores and restores are not implemented that way [%s:%d]", __FILE__, __LINE__);
                        error = 1;
                    }
                    break;

                case EXPR_RESTORE_ADDRESS:
                    index = stashed_address;
                    stash_calls --;
                    if (stash_calls < 0) {
                        log_msg(LP_WARNING, ".restore_address was called before a new address was stored [%s:%d]", __FILE__, __LINE__);
                    }
                    break;
                
                case EXPR_RESERVE:
                    index += parse_immediate(instruction[instruction_index].expression[0].tokens[1].raw);
                    break;
                
                default:
                    log_msg(LP_ERROR, "Encountered unknown addressing expression \"%s\" [%s:%d]", expression_type_string[instruction[instruction_index].expression[0].type], __FILE__, __LINE__);
                    break;
            }
            instruction_index ++;
            if (index > *binary_size) {
                *binary_size = index;
            }
            //log_msg(LP_DEBUG, "is_address");
            continue;
        }
        if (instruction[instruction_index].expression[0].type == EXPR_SEGMENT_CODE ||
            instruction[instruction_index].expression[0].type == EXPR_SEGMENT_DATA ||
            instruction[instruction_index].expression[0].tokens[0].type == TT_LABEL ||
            instruction[instruction_index].expression[0].type == EXPR_SECTION_START_NOCACHE ||
            instruction[instruction_index].expression[0].type == EXPR_SECTION_END_NOCACHE
        ) {
            instruction_index ++;
            //log_msg(LP_DEBUG, "seg code");
            continue;
        } 
        
        if (index <= SEGMENT_CODE_END || (index > SEGMENT_CODE_END && (options & AO_PAD_SEGMENT_BREACH_WITH_ZERO))) {
            if (instruction[instruction_index].expression[0].type == EXPR_DEREF_LABEL) {
                error |= safe_write(bin, index++, instruction[instruction_index].raw_data & 0x00ff, written, options);
                error |= safe_write(bin, index++, instruction[instruction_index].raw_data >> 8, written, options);
                if (index > *binary_size) {
                    *binary_size = index;
                }
                instruction_index ++;
                //log_msg(LP_DEBUG, "seg code");
                continue;
            } 
            if (instruction[instruction_index].expression[0].type == EXPR_INCBIN) {
                char* filename = calloc(strlen(instruction[instruction_index].expression[0].tokens[1].raw) - 1, 1);
                memcpy(filename, instruction[instruction_index].expression[0].tokens[1].raw + 1, strlen(instruction[instruction_index].expression[0].tokens[1].raw + 1));
                filename[strlen(filename) - 1] = '\0';
                //log_msg(LP_INFO, "filename: %s", filename);
                long filesize;
                uint8_t* content = (uint8_t*) read_file(filename, &filesize);
                for (long i = 0; i < filesize; i++) {
                    error |= safe_write(bin, index++, content[i], written, options);
                    //bin[index++] = content[i];
                    if (index > *binary_size) {
                        *binary_size = index;
                    }
                }
                instruction_index ++;
                //log_msg(LP_DEBUG, "incbin");
                continue;
            }
            // this here has to be checked last, else weird offsets occure
            if (instruction[instruction_index].is_raw_data) {
                //printf("is raw data! %d\n", instruction_index);
                if (instruction[instruction_index].data_size_in_bytes == 2) {
                    if (instruction[instruction_index].byte_aligned) {
                        //printf("aligned!\n");
                        error |= safe_write(bin, index++, instruction[instruction_index].raw_data & 0x00ff, written, options);
                        error |= safe_write(bin, index++, (instruction[instruction_index].raw_data & 0xff00) >> 8, written, options);
                        instruction_index ++;
                        if (index > *binary_size) {
                            *binary_size = index;
                        }
                    } else {
                        //printf("unaligned!\n");
                        error |= safe_write(bin, index++, instruction[instruction_index].raw_data & 0x00ff, written, options);
                        instruction_index ++;
                        if (index > *binary_size) {
                            *binary_size = index;
                        }
                    }
                } else if (instruction[instruction_index].data_size_in_bytes == 1) {
                    error |= safe_write(bin, index++, instruction[instruction_index].raw_data & 0x00ff, written, options);
                    instruction_index ++;
                    if (index > *binary_size) {
                        *binary_size = index;
                    }
                } else {
                    log_msg(LP_ERROR, "Parsing instruction: data size does not match word or byte size (%d) [%s:%d]", instruction[instruction_index].data_size_in_bytes, __FILE__, __LINE__);
                    #ifdef STACKTRACE_SAFEGUARD
                        stacktrace_print();
                        stacktrace_free();
                    #endif
                    return NULL;
                }
                //log_msg(LP_DEBUG, "raw data");
                continue;
            }

            // writing the instruction
            int tmp = instruction[instruction_index].instruction;
            while (tmp > 0x7f) {
                error |= safe_write(bin, index++, EXT | ((instruction[instruction_index].no_cache != 0) << 7), written, options);
                tmp -= 0x80;
            }
            error |= safe_write(bin, index++, tmp | ((instruction[instruction_index].no_cache != 0) << 7), written, options);
            
            // writing the instruction arguments
            if (instruction_encoding[instruction[instruction_index].instruction].argument_count > 0) {
                error |= safe_write(bin, index++, instruction[instruction_index].admr | (instruction[instruction_index].admx << 3), written, options);
                for (int i = 0; i < instruction[instruction_index].argument_bytes; i++) {
                    error |= safe_write(bin, index++, (uint8_t) instruction[instruction_index].arguments[i], written, options);
                }
            }
        }
        instruction_index ++;
        if (index > *binary_size) {
            *binary_size = index;
        }
    }


    if (stash_calls != 0) {
        log_msg(LP_WARNING, "Number of .store_address and .restore_address do not match [%s:%d]", __FILE__, __LINE__);
    }
    
    if (error && (options & AO_ERROR_ON_OVERLAP)) {
        log_msg(LP_ERROR, "Parsing instruction: The machine code produced is overlapping with existing code, likely due to missplaced \".address\" operations [%s:%d]", __FILE__, __LINE__);
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_print();
            stacktrace_free();
        #endif
        return NULL;
    }

    free(written);

    //*binary_size = 0xffff; //index;
    //bin = realloc(bin, (size_t) index);
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return bin;
}


uint8_t* assembler_compile(char* content, long* binary_size, uint16_t** segment, int* segment_count, AssembleOption_t options) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] uint8_t* assembler_compile(char* content=%p, long* binary_size=%p, uint16_t** segment=%p, int* segment_count=%p, AssembleOption_t options=0o%o)", __FILE__, __LINE__, content, binary_size, segment, segment_count, options);
    #endif
    // char* content - holds the raw assembly in text form
    // long* binary_size - deref will be overwritten with the final binary size in bytes
    // uint16_t** segment - will be allocated to hold the segment offsets
    // int* segment_count - deref will be overwritten with the final segment count
    // usually each variable should be stack allocated and a reference should be passed. 

    assembler_reset();

    long binary_size_fallback;

    if (!binary_size) {
        log_msg(LP_WARNING, "binary_size was not provided. Consider providing it in order to retrieve final binary size [%s:%d]", __FILE__, __LINE__);
        binary_size = &binary_size_fallback;
    }
    *binary_size = 0;
    if (segment_count && segment) {
        *segment_count = 0;
        *segment = malloc(sizeof(uint16_t));
    }

    jump_label_index = 0;
    const_label_index = 0;

    // split text into lines
    char** line = assembler_split_to_separate_lines(content);

    // remove comments from lines
    assembler_remove_comments(&line);

    // split into separate words
    int word_count;
    char** word = assembler_split_to_words(line, &word_count);

    // tokenize
    int token_count = 0;
    Token_t* token = assembler_parse_words(word, word_count, &token_count);

    // build expression array
    int expression_count = 0;
    Expression_t* expression = assembler_parse_token(token, token_count, &expression_count);

    // build instruction array
    int instruction_count = 0;
    Instruction_t* instruction = assembler_parse_expression(expression, expression_count, &instruction_count, segment, segment_count, options);

    // resolve label
    instruction = assembler_resolve_labels(instruction, instruction_count);

    // to machine code
    uint8_t* machine_code = assembler_parse_instruction(instruction, instruction_count, binary_size, options);

    // free
    int windex = 0;
    while (word[windex]) {
        free(word[windex++]);
    }
    free(word);
    free(token);
    free(expression);
    free(instruction);

    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return machine_code;
}

uint8_t* assembler_compile_from_file(const char* filename, long* binary_size, uint16_t** segment, int* segment_count, AssembleOption_t options) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] uint8_t* assembler_compile_from_file(const char* filename=%p, long* binary_size=%p, uint16_t** segment=%p, int* segment_count=%p, AssembleOption_t options=0o%o)", __FILE__, __LINE__, filename, binary_size, segment, segment_count, options);
    #endif
    // load raw text from file
    char* content = read_file(filename, binary_size);
    if (!content) {
        log_msg(LP_ERROR, "read_file failed [%s:%d]", __FILE__, __LINE__);
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_print();
            stacktrace_free();
        #endif
        return NULL;
    }
    uint8_t* machine_code = assembler_compile(content, binary_size, segment, segment_count, options);
    free(content);

    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return machine_code;
}
