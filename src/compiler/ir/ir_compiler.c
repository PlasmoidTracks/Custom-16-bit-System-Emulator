
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "compiler/ir/ir_parser.h"
#include "utils/Log.h"
#include "utils/String.h"
#include "utils/IO.h"
#include "utils/StackTracer.h"

#include "compiler/asm/assembler.h"

#include "compiler/ir/ir_token_name_table.h"
#include "compiler/ir/ir_lexer.h"
#include "compiler/ir/ir_compiler.h"


static void _get_lines(IRParserToken_t* root, unsigned int* first_line, unsigned int* last_line) {
    if (root->child_count == 0) {
        if ((unsigned) root->token.line < *first_line) {
            (*first_line) = root->token.line;
        }
        if ((unsigned) root->token.line > *last_line) {
            (*last_line) = root->token.line;
        }
    }
    for (int i = 0; i < root->child_count; i++) {
        _get_lines(root->child[i], first_line, last_line);
    }
}

static void _get_all_tokens_of_lines(IRParserToken_t* root, IRParserToken_t** list, int capacity, int *index, unsigned first_line, unsigned int last_line) {
    if ((*index) >= capacity) {
        return;
    }
    if (root->child_count == 0) {
        if ((unsigned) root->token.line >= first_line && (unsigned) root->token.line <= last_line) {
            list[(*index)++] = root;
        }
    }
    for (int i = 0; i < root->child_count; i++) {
        _get_all_tokens_of_lines(root->child[i], list, capacity, index, first_line, last_line);
    }
}

static int _show_error_in_syntax_ext(IRParserToken_t* root, IRParserToken_t* AST, int* last_line_shown, int* last_column, int pad, int newline_on_first_line_change) {
    // first, get the line interval of the error
    unsigned int first_line = -1, last_line = 0;
    _get_lines(root, &first_line, &last_line);
    //printf("first: %u, last: %u\n", first_line, last_line);

    // then get the leaf nodes of all nodes that are at those lines
    const int CAPACTIY = 16;
    IRParserToken_t* list[CAPACTIY];
    int index = 0;
    _get_all_tokens_of_lines(AST, list, CAPACTIY, &index, first_line, last_line);
    if (index == 0) return 0;

    int current_line = 0;
    if (last_line_shown) {current_line = *last_line_shown;}

    int current_column = 0; 
    if (last_column && *last_column > 0) {current_column = *last_column;}

    int first = 0;
    char placeholder = ' ';
    for (int i = 0; i < index; i++) {
        if (current_line != list[i]->token.line) {
            current_line = list[i]->token.line;
            current_column = 0;
            if (!first) {
                first = 1;
                if (newline_on_first_line_change) {
                    putchar('\n');
                }
            } else {
                putchar('\n');
            }
            printf("| %4d| ", current_line);
            while (++current_column < list[i]->token.column) {
                putchar(placeholder);
            }
        } else {
            while (++current_column < list[i]->token.column && pad) {
                putchar(placeholder);
            }
        }
        printf("%s", list[i]->token.raw);
        current_column += strlen(list[i]->token.raw)-1;
    }
    if (index >= CAPACTIY) {
        printf(" ...\n| %4d| ...", current_line + 1);
    }

    if (last_line_shown) {*last_line_shown = current_line;}
    if (last_column) {*last_column = current_column;}

    return 1;
}

// int* at and int* padalign MUST to be initialized as -1
static VariableModifier_t _prepass_variable_declaration_get_type_definition(IRParserToken_t* type_definition, int* at, int* padalign) {
    if ((int) type_definition->token.type != IR_PAR_TYPE_DEFINITION) {
        return 0;
    }
    VariableModifier_t modifier = 0;
    for (int i = 0; i < type_definition->child_count; i++) {
        if ((int) type_definition->child[i]->token.type == IR_PAR_TYPE_DEFINITION) {
            modifier |= _prepass_variable_declaration_get_type_definition(type_definition->child[i], at, padalign);
        } else {
            switch (type_definition->child[i]->token.type) {
                case IR_LEX_STACK:
                    modifier |= STACK;
                    break;

                case IR_LEX_STATIC:
                    modifier |= STATIC;
                    break;

                case IR_LEX_VOLATILE:
                    modifier |= VOLATILE;
                    break;

                case IR_LEX_REGISTER:
                    modifier |= REGISTER;
                    break;

                case IR_LEX_MMIO:
                    modifier |= MMIO;
                    break;

                case IR_LEX_TEMP:
                    modifier |= TEMP;
                    break;
                
                case IR_LEX_AT:
                    modifier |= AT;
                    if (*at != -1) {
                        log_msg(LP_WARNING, "Multiple apprearenced of 'at' modifier will use last set value (0x%.4x) [%s:%d]", *at, __FILE__, __LINE__);
                    }
                    *at = parse_immediate(type_definition->child[2]->token.raw);
                    break;

                default:
                    //log_msg(LP_ERROR, "Unknown variable type modifier \"%s\" [%s:%d]", ir_token_name[type_definition->child[i]->token.type], __FILE__, __LINE__);
                    break;
            }
        }
    }

    return modifier;
}

// int* interrupt and int* align MUST to be initialized as -1
static FunctionModifier_t _prepass_function_declaration_get_type_definition(IRParserToken_t* type_definition, int* interrupt, int* align) {
    if ((int) type_definition->token.type != IR_PAR_FUNCTION_MODIFIER) {
        return 0;
    }
    FunctionModifier_t modifier = 0;
    for (int i = 0; i < type_definition->child_count; i++) {
        if ((int) type_definition->child[i]->token.type == IR_PAR_FUNCTION_MODIFIER) {
            modifier |= _prepass_function_declaration_get_type_definition(type_definition->child[i], interrupt, align);
        } else {
            switch (type_definition->child[i]->token.type) {
                case IR_LEX_PERILOGUE:
                    modifier |= PERILOGUE;
                    break;

                case IR_LEX_ATOMIC:
                    modifier |= ATOMIC;
                    break;

                case IR_LEX_REENTRANT:
                    modifier |= REENTRANT;
                    break;

                case IR_LEX_NAKED:
                    modifier |= NAKED;
                    break;

                case IR_LEX_INTERRUPT:
                    modifier |= INTERRUPT;
                    if (*interrupt != -1) {
                        log_msg(LP_WARNING, "Multiple apprearenced of 'interrupt' modifier will use last set value (0x%.4x) [%s:%d]", *interrupt, __FILE__, __LINE__);
                    }
                    *interrupt = parse_immediate(type_definition->child[2]->token.raw);
                    break;

                case IR_LEX_LOCAL:
                    modifier |= LOCAL;
                    break;

                case IR_LEX_FILELOCAL:
                    modifier |= FILELOCAL;
                    break;

                case IR_LEX_GLOBAL:
                    modifier |= GLOBAL;
                    break;

                default:
                    //log_msg(LP_ERROR, "Unknown variable type modifier \"%s\" [%s:%d]", ir_token_name[type_definition->child[i]->token.type], __FILE__, __LINE__);
                    break;
            }
        }
    }

    return modifier;
}


static void _list_append(void** list, int* list_length, size_t size, void* data) {
    if (!list_length) {
        log_msg(LP_ERROR, "NULL pointer [%s:%d]", __FILE__, __LINE__);
        return;
    }
    *list = realloc(*list, size * ((*list_length) + 1));
    memcpy((char*)(*list) + (size * (*list_length)), data, size);
    (*list_length) ++;
}


static void _prepass_variable(IRParserToken_t* AST, Variable_t** variable_list_ptr, int* variable_list_length_ptr, int inside_function_definition, int* scope_index_ptr) {
    //log_msg(LP_DEBUG, "%s: %d", ir_token_name[AST->token.type], inside_function_definition);
    if ((int) AST->token.type == IR_PAR_FUNCTION_DEFINITION && AST->variant == 0) {
        (*scope_index_ptr) ++;
    }

    if ((int) AST->token.type == IR_PAR_VARIABLE_DECLARATION) {
        int at = -1;
        int padalign = -1;
        VariableModifier_t modifier = _prepass_variable_declaration_get_type_definition(AST->child[0], &at, &padalign);
        char* name = AST->child[4]->token.raw;
        int size = 0;
        switch (AST->child[2]->token.type) {
            case IR_LEX_NUMBER: {
                size = parse_immediate(AST->child[2]->token.raw);
                break;
            }

            default:
                log_msg(LP_ERROR, "Unexpected token as variable size \"%s\" [%s:%d]", ir_token_name[AST->child[2]->child[0]->token.type], __FILE__, __LINE__);
                break;
        }

        //log_msg(LP_DEBUG, "tm:%.4x, n:%s, s:%d, si:%d, v:%d, at:%.4x", modifier, name, size, scope_index, vla, at);

        Variable_t variable = {
            .token = AST, 
            .at = at, 
            .modifier = modifier, 
            .name = name, 
            .size = size, 
            .scope_index = inside_function_definition ? (*scope_index_ptr) : -1, 
        };

        _list_append((void*) variable_list_ptr, variable_list_length_ptr, sizeof(Variable_t), &variable);

        return;
    }

    for (int i = 0; i < AST->child_count; i++) {
        _prepass_variable(AST->child[i], variable_list_ptr, variable_list_length_ptr, inside_function_definition || (int) AST->token.type == IR_PAR_FUNCTION_DEFINITION, scope_index_ptr);
    }
}


static void _prepass_function(IRParserToken_t* AST, Function_t** function_list_ptr, int* function_list_length_ptr, FunctionModifier_t modifier, int interrupt, int align, int* scope_index_ptr) {

    if ((int) AST->token.type == IR_PAR_FUNCTION_DEFINITION) {
        if (AST->variant == 0) {
            (*scope_index_ptr) ++;
        }

        if (AST->variant == 2) {
            FunctionModifier_t fetched_modifier = _prepass_function_declaration_get_type_definition(AST->child[0], &interrupt, &align);
            _prepass_function(AST->child[1], function_list_ptr, function_list_length_ptr, fetched_modifier, interrupt, align, scope_index_ptr);
        } else {
            char* name = AST->child[0]->token.raw;

            Function_t function = {
                .token = AST, 
                .modifier = modifier, 
                .name = name, 
                .interrupt = interrupt, 
                .align = align, 
                .stack_allocation = 0, 
                .label_count = 0, 
                .scope_index = (*scope_index_ptr), 
            };

            _list_append((void*) function_list_ptr, function_list_length_ptr, sizeof(Function_t), &function);
        }

        return;
    }

    for (int i = 0; i < AST->child_count; i++) {
        _prepass_function(AST->child[i], function_list_ptr, function_list_length_ptr, 0, -1, -1, scope_index_ptr);
    }
}


int show_error_in_syntax(IRParserToken_t* root, IRParserToken_t* AST) {
    int err = _show_error_in_syntax_ext(root, AST, NULL, NULL, 1, 0);
    putchar('\n');
    return err;
}

void ir_prepass_variable(IRParserToken_t* AST, Variable_t** variable_list_ptr, int* variable_list_length_ptr, int* scope_index_ptr) {
    _prepass_variable(AST, variable_list_ptr, variable_list_length_ptr, 0, scope_index_ptr);
}

void ir_prepass_function(IRParserToken_t* AST, Function_t** function_list_ptr, int* function_list_length_ptr, int* scope_index_ptr) {
    _prepass_function(AST, function_list_ptr, function_list_length_ptr, 0, -1, -1, scope_index_ptr);
}

static int _ir_get_function_index_from_name(const char* name, const Function_t* function_list, const int function_list_length) {
    int index = -1;
    for (int i = 0; i < function_list_length; i++) {
        if (strcmp(name, function_list[i].name) == 0) {
            return i;
        }
    }
    return index;
}

int _ir_get_variable_index_from_name(const char* name, const int function_index, const Variable_t* variable_list, const int variable_list_length) {
    int index = -1;
    for (int i = 0; i < variable_list_length; i++) {
        if (variable_list[i].scope_index != function_index && variable_list[i].scope_index != -1) continue;
        if (strcmp(name, variable_list[i].name) == 0) {
            return i;
        }
    }
    return index;
}

Operator_t _ir_parse_operation(IRParserToken_t* node) {
    if ((int) node->token.type != IR_PAR_OPERATOR) {
        log_msg(LP_ERROR, "Argument is not of type IR_PAR_OPERATOR, instead got %s [%s:%d]", ir_lexer_token_literal[node->token.type], __FILE__, __LINE__);
        return (Operator_t) {0};
    }
    Operator_t operator;
    if (node->variant == 0) {
        operator.operation_bytes = 2;
        operator.operation = node->child[0];
        operator.line = node->child[0]->token.line;
    } else if (node->variant == 1) {
        int value = parse_immediate(node->child[1]->child[0]->token.raw);
        operator.operation_bytes = value;
        operator.operation = node->child[3]->child[0];
        operator.line = node->child[0]->token.line;
    } else {
        log_msg(LP_ERROR, "Unknown variant of IR_PAR_OPERATOR (%d) [%s:%d]", node->variant, __FILE__, __LINE__);
        operator.operation = NULL;
        operator.operation_bytes = -1;
    }

    return operator;
}

static void _datagen_recurse_search_assignment_and_remove_recurse(IRParserToken_t* node, IRParserToken_t* parent, const Variable_t* variable_list, const int variable_list_length, const int variable_index, IRParserToken_t** assignment) {
    // find IR_PAR_STATEMENT of variant 1 with children of types/variants expr:5, op:assign, expr:6 where variable matches variable_index
    // once a match is found, set assignment to that statement and delete the subtree (the statement block) from the parent
    if ((int) node->token.type == IR_PAR_STATEMENT) {
        // node is statement
        if (node->variant == 1) {
            // statement is an assignment
            if (node->child[0]->variant == 5 && node->child[2]->variant == 6) {
                // children are of type identifier and immediate
                const char* variable_name = node->child[0]->child[0]->token.raw;
                const int index = _ir_get_variable_index_from_name(variable_name, -1, variable_list, variable_list_length);
                if (index == variable_index) {
                    // found the assignment of the target variable
                    if (assignment) *assignment = node;
                    //return;

                    // now delete subtree from sight
                    // find out which child id node is relative to tree
                    if (parent) {
                        int child_id = -1;
                        for (int i = 0; i < parent->child_count; i++) {
                            if (parent->child[i] == node) {
                                child_id = i;
                                break;
                            }
                        }
                        for (int i = child_id; i < parent->child_count - 1; i++) {
                            log_msg(LP_CRITICAL, "DELETING!");
                            parent->child[i] = parent->child[i + 1];
                        }
                        parent->child_count -= 1;
                    }
                    return;
                }
            }
        }
    }

    for (int i = 0; i < node->child_count; i++) {
        _datagen_recurse_search_assignment_and_remove_recurse(node->child[i], node, variable_list, variable_list_length, variable_index, assignment);
        if (assignment && *assignment) {
            return;
        }
    }
}

static void _datagen_recurse_search_assignment_and_remove(IRParserToken_t** roots, int parser_root_count, const Variable_t* variable_list, const int variable_list_length, const int variable_index, IRParserToken_t** assignment) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] static IRParserToken_t* _datagen_recurse_search_assignment_and_remove(IRParserToken_t** roots=%p, int parser_root_count=%d, const Variable_t* variable_list=%p, const int variable_list_length=%d, const int variable_index=%d)", 
            __FILE__, __LINE__, roots, parser_root_count, variable_list, variable_list_length, variable_index
        );
    #endif
    
    if (!assignment) {
        log_msg(LP_ERROR, "Expected assignment to be not NULL, got NULL instead [%s:%d]", __FILE__, __LINE__);
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_panic();
            stacktrace_free();
        #endif
        return;
    }
    if (assignment && *assignment) {
        log_msg(LP_WARNING, "assignment was not set to NULL prior to calling _datagen_recurse_search_assignment_and_remove. Setting to NULL now");
        *assignment = NULL;
    }
    for (int i = 0; i < parser_root_count; i++) {
        // do recursion here, keeping context through pointer
        _datagen_recurse_search_assignment_and_remove_recurse(roots[i], NULL, variable_list, variable_list_length, variable_index, assignment);
        if (assignment && *assignment) {
            return;
        }
    }

    (void) roots;
    (void) parser_root_count;

    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return;
}

static void _datagen_recurse(IRParserToken_t* node, IRParserToken_t** roots, const int parser_root_count, CodeGen_t* codegen, const Variable_t* variable_list, const int variable_list_length, const Function_t* function_list, const int function_list_lenght) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] static void _datagen_recurse(IRParserToken_t* node=%p, IRParserToken_t** roots=%p, CodeGen_t* codegen=%p, const Variable_t* variable_list=%p, const int variable_list_length=%d, const Function_t* function_list=%p, const int function_list_lenght=%d)", __FILE__, __LINE__, node, roots, codegen, variable_list, variable_list_length, function_list, function_list_lenght);
    #endif

    const int BUFLEN = 256;
    char buffer[BUFLEN];

    if ((int) node->token.type == IR_PAR_FUNCTION_DEFINITION) {
        //codegen->context.context = CT_FUNCTION_BODY;
        if (node->variant == 0) {
            log_msg(LP_DEBUG, "Now in context of a function");
            int function_index = _ir_get_function_index_from_name(node->child[0]->token.raw, function_list, function_list_lenght);
            if (function_index == -1) {
                log_msg(LP_ERROR, "Could not get index of function \"%s\" [%s:%d]", node->child[0]->token.raw, __FILE__, __LINE__);
                #ifdef STACKTRACE_SAFEGUARD
                    stacktrace_panic();
                    stacktrace_free();
                #endif
                return;
            }
            codegen->context.function_index = function_index;
            log_msg(LP_DEBUG, "function index: %d", codegen->context.function_index);
        }
    }
    if ((int) node->token.type == IR_PAR_SCOPEEND) {
        codegen->context.context = CT_GLOBAL;
        codegen->context.function_index = -1;
    }


    if ((int) node->token.type == IR_PAR_VARIABLE_DECLARATION) {
        const char* variable_name = node->child[4]->token.raw;
        const int variable_index = _ir_get_variable_index_from_name(variable_name, codegen->context.function_index, variable_list, variable_list_length);
        if (variable_index != -1) {
            // variable exists
            if (variable_list[variable_index].modifier & STATIC) {
                // variable is static
                if (codegen->context.function_index == -1) {
                    // Variable is file global
                    
                    if (variable_list[variable_index].modifier & AT) {
                        snprintf(buffer, 256, ".store_address\n.address 0x%.4x\n", variable_list[variable_index].at);
                        codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                    }

                    IRParserToken_t* assignment = NULL;
                    _datagen_recurse_search_assignment_and_remove(roots, parser_root_count, variable_list, variable_list_length, variable_index, &assignment);
                    if (!assignment) {
                        // here when static global variable has no assignment, thus initialized with .reserve {size}
                        snprintf(buffer, 256, ".reserve 0x%.4x\n", variable_list[variable_index].size);
                        codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                    } else {
                        // here when static global variable has an assignment, thus initialized with .dw/.db
                        const char* immediate = node->child[2]->token.raw;
                        int assign_width = parse_immediate(immediate);
                        int word_count = 0;
                        uint16_t* value = parse_arbitrary_large_value(assignment->child[2]->child[0]->token.raw, &word_count);
                        if (word_count * 2 > assign_width + 1) {
                            log_msg(LP_ERROR, "Assigned value width (%d <= x <= %d) exceeds the assign width (%d) [%s:%d]", word_count * 2 - 1, word_count * 2, assign_width, __FILE__, __LINE__);
                            #ifdef STACKTRACE_SAFEGUARD
                                stacktrace_panic();
                                stacktrace_free();
                            #endif
                            return;
                        }
                        int processed_bytes = 0;
                        snprintf((char*) variable_list[variable_index].static_name, 128, ".__static_%s_%s", codegen->filename, variable_list[variable_index].name);
                        snprintf(buffer, 256, "%s\n", variable_list[variable_index].static_name);
                        codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                        int index = 0;
                        while (processed_bytes < assign_width) {
                            if (assign_width - processed_bytes == 1) {
                                snprintf(buffer, 256, ".db 0x%.2x\n", value[index] & 0x00ff);
                                codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                                processed_bytes += 1;
                            } else {
                                snprintf(buffer, 256, ".dw 0x%.4x\n", value[index]);
                                codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                                processed_bytes += 2;
                            }
                            index ++;
                        }
                        while (processed_bytes < variable_list[variable_index].size) {
                            if (variable_list[variable_index].size - processed_bytes == 1) {
                                snprintf(buffer, 256, ".db 0x00\n");
                                codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                                processed_bytes += 1;
                            } else {
                                snprintf(buffer, 256, ".dw 0x0000\n");
                                codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                                processed_bytes += 2;
                            }
                        }
                    }
                } else {
                    // variable is function local
                    snprintf((char*) variable_list[variable_index].static_name, 128, ".__static_%s_%s_%s\n", codegen->filename, &function_list[codegen->context.function_index].name[1], variable_list[variable_index].name);
                    snprintf(buffer, 256, "%s\n", variable_list[variable_index].static_name);
                    codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                    snprintf(buffer, 256, ".reserve 0x%.4x\n", variable_list[variable_index].size);
                    codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                }
                    
                if (variable_list[variable_index].modifier & AT) {
                    snprintf(buffer, 256, ".restore_address\n");
                    codegen->data = append_to_output(codegen->data, &codegen->data_index, buffer);
                }
            }
        }
    }

    if ((int) node->token.type == IR_PAR_STATEMENT) {
        // TODO
    }


    for (int i = 0; i < node->child_count; i++) {
        _datagen_recurse(node->child[i], roots, parser_root_count, codegen, variable_list, variable_list_length, function_list, function_list_lenght);
    }
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return;
}


static void _codegen_recurse(IRParserToken_t* node, CodeGen_t* codegen, const Variable_t* variable_list, const int variable_list_length, Function_t* function_list, const int function_list_lenght) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] static void _codegen_recurse(IRParserToken_t* node=%p, CodeGen_t* codegen=%p, const Variable_t* variable_list=%p, const int variable_list_length=%d, const Function_t* function_list=%p, const int function_list_lenght=%d)", __FILE__, __LINE__, node, codegen, variable_list, variable_list_length, function_list, function_list_lenght);
    #endif

    const int BUFLEN = 256;
    char buffer[BUFLEN];

    if ((int) node->token.type == IR_PAR_FUNCTION_DEFINITION) {
        if (node->variant == 0) {
            log_msg(LP_DEBUG, "Now in context of a function");
            int function_index = _ir_get_function_index_from_name(node->child[0]->token.raw, function_list, function_list_lenght);
            if (function_index == -1) {
                log_msg(LP_ERROR, "Could not get index of function \"%s\" [%s:%d]", node->child[0]->token.raw, __FILE__, __LINE__);
                #ifdef STACKTRACE_SAFEGUARD
                    stacktrace_panic();
                    stacktrace_free();
                #endif
                return;
            }
            codegen->context.function_index = function_index;
            log_msg(LP_DEBUG, "function index: %d", codegen->context.function_index);

            if (function_list[function_index].modifier & GLOBAL) { // || !(function_list[function_index].modifier & (LOCAL | FILELOCAL | GLOBAL))) {
                snprintf(buffer, BUFLEN, "%s\n", function_list[codegen->context.function_index].name);
                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
            } else if (function_list[function_index].modifier & FILELOCAL) {
                snprintf(buffer, BUFLEN, "%s_%s\n", function_list[codegen->context.function_index].name, codegen->filename);
                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
            } else if (function_list[function_index].modifier & LOCAL) {
                log_msg(LP_ERROR, "Function definition cannot be local [%s:%d]", __FILE__, __LINE__);
                #ifdef STACKTRACE_SAFEGUARD
                    stacktrace_panic();
                    stacktrace_free();
                #endif
                return;
            } else if (!(function_list[function_index].modifier & (GLOBAL | FILELOCAL | LOCAL))) {
                log_msg(LP_WARNING, "Function scope omitted, setting to file-local by default [%s:%d]", __FILE__, __LINE__);
                snprintf(buffer, BUFLEN, "%s_%s\n", function_list[codegen->context.function_index].name, codegen->filename);
                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
            }

            if (function_list[codegen->context.function_index].modifier & ATOMIC) {
                log_msg(LP_DEBUG, "Adding atomic preamble");
                snprintf(buffer, BUFLEN, "pushsr\nsemi\n");
                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
            }
            if (function_list[codegen->context.function_index].modifier & REENTRANT) {
                log_msg(LP_DEBUG, "Adding reentrant preamble");
                snprintf(buffer, BUFLEN, "push r0\npush r1\npush r2\n");
                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
            }
            if (function_list[codegen->context.function_index].modifier & PERILOGUE) {
                log_msg(LP_DEBUG, "Adding perilogue preamble");
                snprintf(buffer, BUFLEN, "push r3\nmov r3, sp\n");
                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
            }
            log_msg(LP_DEBUG, "Reserving static stack memory of %d bytes", function_list[codegen->context.function_index].stack_allocation);
            snprintf(buffer, BUFLEN, "sub sp, 0x%.4x\n", function_list[codegen->context.function_index].stack_allocation);
            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
        }
        codegen->context.context = CT_FUNCTION_BODY;
    }
    if ((int) node->token.type == IR_PAR_SCOPEEND) {
        log_msg(LP_DEBUG, "function index: %d", codegen->context.function_index);
        if (function_list[codegen->context.function_index].modifier & PERILOGUE) {
            log_msg(LP_DEBUG, "Adding perilogue postamble", function_list[codegen->context.function_index].stack_allocation);
            snprintf(buffer, BUFLEN, "mov sp, r3\npop r3\n");
            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
        }
        if (function_list[codegen->context.function_index].modifier & REENTRANT) {
            log_msg(LP_DEBUG, "Adding reentrant postamble", function_list[codegen->context.function_index].stack_allocation);
            snprintf(buffer, BUFLEN, "pop r2\npop r1\npop r0\n");
            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
        }
        if (function_list[codegen->context.function_index].modifier & ATOMIC) {
            log_msg(LP_DEBUG, "Adding atomic postamble", function_list[codegen->context.function_index].stack_allocation);
            snprintf(buffer, BUFLEN, "popsr\n");
            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
        }
        log_msg(LP_DEBUG, "adding return");
        snprintf(buffer, BUFLEN, "ret\n");
        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
        log_msg(LP_DEBUG, "Now in global context");
        codegen->context.context = CT_GLOBAL;
    }


    if ((int) node->token.type == IR_PAR_VARIABLE_DECLARATION) {
        // ignore, since we already build the stack allocation. However we might need to handle it soon anyway because of modifiers... 
    }

    if ((int) node->token.type == IR_PAR_STATEMENT) {
        // CURRENT ISSUE: How do we parse stuff like "a {16}= 0x1234567890abcdef1234567890abcdef"?
        if (node->variant == 1) {
            // expr1 op expr2
            // first we need to check the operator, since this determines the operation scale ("{THIS VALUE}+=")
            const Operator_t operation = _ir_parse_operation(node->child[1]);
            //log_msg(LP_CRITICAL, "op: %s, bytes: %d", operation.operation->child[0]->token.raw, operation.operation_bytes);
            // we first need to check what kind of expression expr1 is
            const IRParserToken_t* expr1 = node->child[0];
            if ((int) expr1->token.type != IR_PAR_EXPRESSION) {
                log_msg(LP_ERROR, "Expected child token of statement to be of type expression, got \"%s\" instead [%s:%d]", token_type_string[expr1->token.type]);
                #ifdef STACKTRACE_SAFEGUARD
                    stacktrace_panic();
                    stacktrace_free();
                #endif
                return;
            }
            // get value of expr2 to r1
            const IRParserToken_t* expr2 = node->child[2];
            if ((int) expr2->token.type != IR_PAR_EXPRESSION) {
                log_msg(LP_ERROR, "Expected child token of statement to be of type expression, got \"%s\" instead [%s:%d]", token_type_string[expr2->token.type], __FILE__, __LINE__);
                #ifdef STACKTRACE_SAFEGUARD
                    stacktrace_panic();
                    stacktrace_free();
                #endif
                return;
            }
            uint16_t* values;
            if (expr2->variant == 6) {
                // expression is numerical value
                const char* number = expr2->child[0]->token.raw;
                int word_count = 0;
                values = parse_arbitrary_large_value(number, &word_count);
                if (!values) {
                    log_msg(LP_ERROR, "Could not parse arbitrary value (\"%s\"), either it is malformed or it is not a hexadecimal [%s:%d]", number, __FILE__, __LINE__);
                    #ifdef STACKTRACE_SAFEGUARD
                        stacktrace_panic();
                        stacktrace_free();
                    #endif
                    return;
                }
                if (word_count > operation.operation_bytes / 2 + 1) {
                    log_msg(LP_WARNING, "operation in line %d uses more bytes (%d/%d) in argument than the operation permits (%d) [%s:%d]", operation.line, word_count*2-1, word_count*2, operation.operation_bytes, __FILE__, __LINE__);
                }
            }

            int processed_bytes = 0;
            int index = 0;
            while (processed_bytes < operation.operation_bytes) {
                char* variable_name;
                int variable_index;
                //log_msg(LP_CRITICAL, "%.4x", values[index]);
                if (expr2->variant == 6) {
                    // expression is immediate
                    if (operation.operation_bytes - processed_bytes >= 2) {
                        snprintf(buffer, BUFLEN, "mov r1, 0x%.4x\n", values[index] & 0xffff);
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                    } else if (operation.operation_bytes - processed_bytes == 1) {
                        if (values[index] & 0xff00) {
                            log_msg(LP_WARNING, "operation in line %d uses more bytes in argument than the operation permits, last 8 bits will be truncated (0x%.4x -> 0x00%.2x)! [%s:%d]", operation.line, values[index], values[index] & 0x00ff, __FILE__, __LINE__);
                        }
                        snprintf(buffer, BUFLEN, "movb r1, 0x%.4x\n", values[index] & 0xffff);
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        //snprintf(buffer, BUFLEN, "and r1, 0x00ff\n");
                        //codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                    }
                } else if (expr2->variant == 1) {
                    // expression is composite (ex.: dereference)
                    const IRParserToken_t* expr2_1 = expr2->child[1];
                    if (expr2_1->variant == 5) {
                        // expression is variable dereference
                        variable_name = expr2_1->child[0]->token.raw;
                        variable_index = _ir_get_variable_index_from_name(variable_name, codegen->context.function_index, variable_list, variable_list_length);
                        if (variable_list[variable_index].size != 2) {
                            log_msg(LP_ERROR, "Dereferenced variable (\"%s\") must be of size 2, got size %d instead [%s:%d]", variable_list[variable_index].name, variable_list[variable_index].size, __FILE__, __LINE__);
                            #ifdef STACKTRACE_SAFEGUARD
                                stacktrace_panic();
                                stacktrace_free();
                            #endif
                            return;
                        }
                        char* nc_modifier = (variable_list[variable_index].modifier & VOLATILE) ? "%" : "";
                        snprintf(buffer, BUFLEN, "%smov r0, [r3 + 0x%.4x]\n", nc_modifier, (-variable_list[variable_index].offset - variable_list[variable_index].size) & 0xffff);
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        if (index > 0) {
                            snprintf(buffer, BUFLEN, "add r0, 0x%.4x\n", (2 * index) & 0xffff);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                        snprintf(buffer, BUFLEN, "%smov r1, [r0]\n", nc_modifier);
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                    } else if (expr2_1->variant == 6) {
                        // expression is immediate dereference
                        int value = parse_immediate(expr2_1->child[0]->token.raw);
                        value += index * 2;
                        if (operation.operation_bytes - processed_bytes >= 2) {
                            snprintf(buffer, BUFLEN, "mov r1, [0x%.4x]\n", value & 0xffff);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        } else if (operation.operation_bytes - processed_bytes == 1) {
                            snprintf(buffer, BUFLEN, "movb r1, [0x%.4x]\n", value & 0xffff);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                            //snprintf(buffer, BUFLEN, "and r1, 0x00ff\n");
                            //codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                    } else if (expr2_1->variant == 8) {
                        // expression is label dereference
                        if (operation.operation_bytes - processed_bytes >= 2) {
                            snprintf(buffer, BUFLEN, "mov r1, [%s]\n", expr2_1->child[0]->token.raw);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        } else if (operation.operation_bytes - processed_bytes == 1) {
                            snprintf(buffer, BUFLEN, "movb r1, [%s]\n", expr2_1->child[0]->token.raw);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                            //snprintf(buffer, BUFLEN, "and r1, 0x00ff\n");
                            //codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                    }
                } else if (expr2->variant == 7) {
                    // expression is label
                    if (operation.operation_bytes != 2) {
                        log_msg(LP_ERROR, "Label assignment must be of operating size 2, got size %d instead [%s:%d]", expr2->child[0]->token.raw, operation.operation_bytes, __FILE__, __LINE__);
                        #ifdef STACKTRACE_SAFEGUARD
                            stacktrace_panic();
                            stacktrace_free();
                        #endif
                        return;
                    } 
                    snprintf(buffer, BUFLEN, "mov r1, %s\n", expr2->child[0]->token.raw);
                    codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                } else if (expr2->variant == 2) {
                    // expression is reference
                    const IRParserToken_t* expr2_1 = expr2->child[1];
                    if (expr2_1->variant == 5) {
                        // expression is variable reference
                        variable_name = expr2_1->child[0]->token.raw;
                        variable_index = _ir_get_variable_index_from_name(variable_name, codegen->context.function_index, variable_list, variable_list_length);
                        if (operation.operation_bytes != 2) {
                            log_msg(LP_ERROR, "Reference must be of operating size 2, got size %d instead [%s:%d]", operation.operation_bytes, __FILE__, __LINE__);
                            #ifdef STACKTRACE_SAFEGUARD
                                stacktrace_panic();
                                stacktrace_free();
                            #endif
                            return;
                        }
                        snprintf(buffer, BUFLEN, "lea r1, [r3 + 0x%.4x]\n", (-variable_list[variable_index].offset - variable_list[variable_index].size) & 0xffff);
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                    } else if (expr2_1->variant == 6) {
                        // expression is immediate reference
                        log_msg(LP_ERROR, "Immediate rvalues cannot be referenced [%s:%d]", __FILE__, __LINE__);
                        #ifdef STACKTRACE_SAFEGUARD
                            stacktrace_panic();
                            stacktrace_free();
                        #endif
                        return;
                    } else if (expr2_1->variant == 0) {
                        // expression is dynamic stack allocation
                        const IRParserToken_t* expr2_1_1 = expr2_1->child[1];
                        if (expr2_1_1->variant == 4) {
                            int value = parse_immediate(expr2_1_1->child[0]->token.raw);
                            snprintf(buffer, BUFLEN, "sub sp, 0x%.4x\nlea r1, [sp]\n", value);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        } else if (expr2_1_1->variant == 3) {
                            variable_name = expr2_1_1->child[0]->token.raw;
                            variable_index = _ir_get_variable_index_from_name(variable_name, codegen->context.function_index, variable_list, variable_list_length);
                            char* nc_modifier = (variable_list[variable_index].modifier & VOLATILE) ? "%" : "";
                            snprintf(buffer, BUFLEN, "%smov r0, [r3 + 0x%.4x]\nmov r1, [r0]\nsub sp, r1\nlea r1, [sp]\n", nc_modifier, (-variable_list[variable_index].offset - variable_list[variable_index].size) & 0xffff);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                    }
                } else if (expr2->variant == 5) {
                    // expression is variable
                    variable_name = expr2->child[0]->token.raw;
                    variable_index = _ir_get_variable_index_from_name(variable_name, codegen->context.function_index, variable_list, variable_list_length);
                    char* nc_modifier = (variable_list[variable_index].modifier & VOLATILE) ? "%" : "";
                    if (operation.operation_bytes - processed_bytes >= 2) {
                        if (variable_list[variable_index].modifier & STACK) {
                            snprintf(buffer, BUFLEN, "%smov r1, [r3 + 0x%.4x]\n", nc_modifier, (2 * index - variable_list[variable_index].offset - variable_list[variable_index].size) & 0xffff);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        } else if (variable_list[variable_index].modifier & REGISTER) {
                            snprintf(buffer, BUFLEN, "%smov r1, r2 \n", nc_modifier);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        } else if (variable_list[variable_index].modifier & STATIC) {
                            snprintf(buffer, BUFLEN, "%smov r1, [%s + 0x%.4x]\n", nc_modifier, variable_list[variable_index].static_name, processed_bytes);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                    } else if (operation.operation_bytes - processed_bytes == 1) {
                        if (variable_list[variable_index].modifier & STACK) {
                            snprintf(buffer, BUFLEN, "%smovb r1, [r3 + 0x%.4x]\n", nc_modifier, (2 * index - variable_list[variable_index].offset - variable_list[variable_index].size) & 0xffff);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                            //snprintf(buffer, BUFLEN, "and r1, 0x00ff\n");
                            //codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        } else if (variable_list[variable_index].modifier & REGISTER) {
                            log_msg(LP_ERROR, "Register variable may not be used as rvalue on non 2 operation bytes, got %d operation bytes instead [%s:%d]", operation.operation_bytes, __FILE__, __LINE__);
                            #ifdef STACKTRACE_SAFEGUARD
                                stacktrace_panic();
                                stacktrace_free();
                            #endif
                            return;
                        } else if (variable_list[variable_index].modifier & STATIC) {
                            snprintf(buffer, BUFLEN, "%smovb r1, [%s + 0x%.4x]\n", nc_modifier, variable_list[variable_index].static_name, processed_bytes);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                            //snprintf(buffer, BUFLEN, "and r1, 0x00ff\n");
                            //codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                    }
                }

                // get pointer of expr1 to r0
                if (expr1->variant == 5) {
                    // expression is plain variable
                    variable_name = expr1->child[0]->token.raw;
                    variable_index = _ir_get_variable_index_from_name(variable_name, codegen->context.function_index, variable_list, variable_list_length);
                    if (variable_list[variable_index].modifier & STACK) {
                        snprintf(buffer, BUFLEN, "lea r0, [r3 + 0x%.4x]\n", (2 * index - variable_list[variable_index].offset - variable_list[variable_index].size) & 0xffff);
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                    } else if (variable_list[variable_index].modifier & STATIC) {
                        if (codegen->context.function_index == -1) {
                            log_msg(LP_ERROR, "Static variable (\"%s\") may only have at most ONE assignment at file-local scope [%s:%d]", variable_name, __FILE__, __LINE__);
                            #ifdef STACKTRACE_SAFEGUARD
                                stacktrace_panic();
                                stacktrace_free();
                            #endif
                            return;
                        } else {
                            snprintf(buffer, BUFLEN, "mov r0, .__static_%s_%s_%s\n", codegen->filename, &function_list[codegen->context.function_index].name[1], variable_name);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                    }
                } else if (expr1->variant == 1) {
                    // expression is dereference
                    const IRParserToken_t* expr1_1 = expr1->child[1];
                    if (expr1_1->variant == 5) {
                        // expression is variable dereference
                        variable_name = expr1_1->child[0]->token.raw;
                        variable_index = _ir_get_variable_index_from_name(variable_name, codegen->context.function_index, variable_list, variable_list_length);
                        snprintf(buffer, BUFLEN, "mov r0, [r3 + 0x%.4x]\n", (2 * index - variable_list[variable_index].offset - variable_list[variable_index].size) & 0xffff);
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                    } else if (expr1_1->variant == 6) {
                        // expression is variable dereference
                        int value = parse_immediate(expr1_1->child[0]->token.raw);
                        snprintf(buffer, BUFLEN, "mov r0, 0x%.4x\n", value & 0xffff);
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                    }
                } else if (expr1->variant == 6) {
                    log_msg(LP_ERROR, "lvalue may not be an immediate, at line %d [%s:%d]", expr1->child[0]->token.line, __FILE__, __LINE__);
                    #ifdef STACKTRACE_SAFEGUARD
                        stacktrace_panic();
                        stacktrace_free();
                    #endif
                    return;
                }

                if ((int) operation.operation->token.type == IR_PAR_ASSIGN) {
                    if (variable_list[variable_index].modifier & (STACK | STATIC)) {
                        char* nc_modifier = (variable_list[variable_index].modifier & VOLATILE) ? "%" : "";
                        if (operation.operation_bytes - processed_bytes >= 2) {
                            snprintf(buffer, BUFLEN, "%smov [r0], r1\n", nc_modifier);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        } else if (operation.operation_bytes - processed_bytes == 1) {
                            snprintf(buffer, BUFLEN, "%smovb [r0], r1\n", nc_modifier);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                    } else if (variable_list[variable_index].modifier & REGISTER) {
                        snprintf(buffer, BUFLEN, "mov r2, r1\n");
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                    }
                } else if ((int) operation.operation->token.type == IR_LEX_INTEGER_PLUS_EQUAL || 
                           (int) operation.operation->token.type == IR_LEX_INTEGER_MINUS_EQUAL ||
                           (int) operation.operation->token.type == IR_LEX_SATURATED_INTEGER_PLUS_EQUAL || 
                           (int) operation.operation->token.type == IR_LEX_SATURATED_INTEGER_MINUS_EQUAL) {
                    char* opc;
                    switch (operation.operation->token.type) {
                        case IR_LEX_INTEGER_PLUS_EQUAL:
                            opc = (processed_bytes == 0) ? "add" : "adc";
                            break;
                        case IR_LEX_INTEGER_MINUS_EQUAL:
                            opc = (processed_bytes == 0) ? "sub" : "sbc";
                            break;
                        case IR_LEX_SATURATED_INTEGER_PLUS_EQUAL:
                            opc = (operation.operation_bytes == 2) ? "ssa" : (processed_bytes == 0) ? "add" : "adc";
                            break;
                        case IR_LEX_SATURATED_INTEGER_MINUS_EQUAL:
                            opc = (operation.operation_bytes == 2) ? "sss" : (processed_bytes == 0) ? "sub" : "sbc";
                            break;
                        default:
                            log_msg(LP_CRITICAL, "IMPOSSIBLE! [%s:%d]", __FILE__, __LINE__);
                            break;
                    }
                    char* nc_modifier = (variable_list[variable_index].modifier & VOLATILE) ? "%" : "";
                    if (variable_list[variable_index].modifier & (STACK | STATIC)) {
                        if (operation.operation_bytes - processed_bytes >= 2) {
                            snprintf(buffer, BUFLEN, "%s%s [r0], r1\n", nc_modifier, opc);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        } else if (operation.operation_bytes - processed_bytes == 1) {
                            snprintf(buffer, BUFLEN, "%s%s r1, [r0]\n%smovb [r0], r1\n", nc_modifier, opc, nc_modifier);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                    } else if (variable_list[variable_index].modifier & REGISTER) {
                        snprintf(buffer, BUFLEN, "%s%s r2, r1\n", nc_modifier, opc);
                        codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                    }
                    if ((int) operation.operation->token.type == IR_LEX_SATURATED_INTEGER_PLUS_EQUAL) {
                        if (operation.operation_bytes > 2 && processed_bytes >= operation.operation_bytes - 2) {
                            // here only if we need to do the cascading saturation from overflow at the most significant byte
                            // we know last operation was adc r1, [r0]
                            // so if r1 is now negative (r1>=0x8000) and before wasnt negative (r1 - [r0] < 0x8000)
                            // in other words, if 0x8000 - r1 <= [r0]
                            // WE NEED TO DIFFERENTIATE BETWEEN 2-byte and 1-byte OPERATION!
                            if (operation.operation_bytes - processed_bytes == 2) {
                                snprintf(buffer, BUFLEN, "jnsc .label_%s_%x\n", &(function_list[codegen->context.function_index].name[1]), function_list[codegen->context.function_index].label_count);
                                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                                snprintf(buffer, BUFLEN, "mov [r0], 0x7fff\n");
                                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                            } else if (operation.operation_bytes - processed_bytes == 1) {
                                // in the 1-byte case, we just need to compare with 0x0080, thats it!
                                snprintf(buffer, BUFLEN, "jnlsc .label_%s_%x\n", &(function_list[codegen->context.function_index].name[1]), function_list[codegen->context.function_index].label_count);
                                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                                snprintf(buffer, BUFLEN, "movb [r0], 0x007f\n");
                                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                            }
                            // TODO: SKIP if not overflow!!!
                            for (int i = ((processed_bytes-2)>>1)<<1; i >= 0; i-=2) {
                                snprintf(buffer, BUFLEN, "sub r0, 0x0002\n");
                                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                                snprintf(buffer, BUFLEN, "mov [r0], 0xffff\n");
                                codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                            }
                            snprintf(buffer, BUFLEN, ".label_%s_%x\n", &(function_list[codegen->context.function_index].name[1]), function_list[codegen->context.function_index].label_count);
                            codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, buffer);
                        }
                        function_list[codegen->context.function_index].label_count ++;
                    }
                }

                processed_bytes += 2;
                index ++;
            }
            //int value = parse_immediate(number);
            // lastly, apply operator on content of [r0] with r1
        }
    }


    for (int i = 0; i < node->child_count; i++) {
        _codegen_recurse(node->child[i], codegen, variable_list, variable_list_length, function_list, function_list_lenght);
    }
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return;
}

void ir_datagen(IRParserToken_t** roots, CodeGen_t* const codegen, const int parser_root_count, const Variable_t* const variable_list, const int variable_list_length, Function_t* function_list, const int function_list_lenght) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] char* ir_datagen(IRParserToken_t** roots=%p, int parser_root_count=%d, const Variable_t* variable_list=%p, const int variable_list_length=%d, const Function_t* function_list=%p, const int function_list_lenght=%d)", __FILE__, __LINE__, roots, parser_root_count, variable_list, variable_list_length, function_list, function_list_lenght);
    #endif
    // Context object, to keep track of stuff like, are we in a function, or outside, function modifiers, and whatnot
    // TODO

    {char* text = ".data\n";
    codegen->data = append_to_output(codegen->data, &codegen->data_index, text);}
    codegen->context.function_index = -1;

    for (int i = 0; i < parser_root_count; i++) {
        // do recursion here, keeping context through pointer
        _datagen_recurse(roots[i], roots, parser_root_count, codegen, variable_list, variable_list_length, function_list, function_list_lenght);
    }

    (void) roots;
    (void) parser_root_count;

    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return;
}

void ir_codegen(IRParserToken_t** roots, CodeGen_t* codegen, int parser_root_count, const Variable_t* variable_list, const int variable_list_length, Function_t* function_list, const int function_list_lenght) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] char* ir_codegen(IRParserToken_t** roots=%p, int parser_root_count=%d, const Variable_t* variable_list=%p, const int variable_list_length=%d, const Function_t* function_list=%p, const int function_list_lenght=%d)", __FILE__, __LINE__, roots, parser_root_count, variable_list, variable_list_length, function_list, function_list_lenght);
    #endif
    // Context object, to keep track of stuff like, are we in a function, or outside, function modifiers, and whatnot
    // TODO

    {char* text = "call .main\nhlt\n.code\n";
    codegen->assembly = append_to_output(codegen->assembly, &codegen->assembly_index, text);}

    for (int i = 0; i < parser_root_count; i++) {
        // do recursion here, keeping context through pointer
        _codegen_recurse(roots[i], codegen, variable_list, variable_list_length, function_list, function_list_lenght);
    }

    (void) roots;
    (void) parser_root_count;

    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return;
}


char* ir_compile(char* source, long source_length, const char* const source_identifier, IRCompileOption_t options) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] char* ir_compile(char* source=%p, long source_length=%ld, const char* const source_identifier=%p, IRCompileOption_t options=0o%o)", __FILE__, __LINE__, source, source_length, source_identifier, options);
    #endif
    (void) options;

    long parser_root_count;
    IRParserToken_t** parse = ir_parser_parse(source, source_length, &parser_root_count);
    if (!parse) {
        log_msg(LP_ERROR, "parser returned NULL [%s:%d]", __FILE__, __LINE__);
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_free();
        #endif
        return NULL;
    }

    // SECOND PARSING PASS that finalizes and returns a single root, should have custom ruselet again
    

    // Check whether the AST roots consists of only Statements and Function definitions
    int invalid = 0;
    int last_line_shown = -1;
    int last_column_shown = -1;
    for (long i = 0; i < parser_root_count; i++) {
        if ((int) parse[i]->token.type != IR_PAR_STATEMENT && 
            (int) parse[i]->token.type != IR_PAR_FUNCTION_DEFINITION) {
                if (!invalid) {
                    log_msg_inline(LP_ERROR, "\"%s\" - Invalid syntax [%s:%d]", 
                        source_identifier, 
                        __FILE__, 
                        __LINE__
                    );
                }
                _show_error_in_syntax_ext(parse[i], parse[i], &last_line_shown, &last_column_shown, 1, i > 0);
                invalid = 1;
        }
    }
    if (invalid) {
        putchar('\n');
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_free();
        #endif
        return NULL;
    }
    
    // Prepass, collecting all variables and their scope (either global, or inside one of the function scopes (scopebegin - scopeend))
    Variable_t* variable_list = NULL;
    int variable_list_length = 0;
    int scope_index = -1;
    for (int i = 0; i < parser_root_count; i++) {
        ir_prepass_variable(parse[i], &variable_list, &variable_list_length, &scope_index);
    }

    // now give each variable their offsets
    scope_index = 0;
    int offset = 0;
    for (int i = 0; i < variable_list_length; i++) {
        if (variable_list[i].scope_index != scope_index) {
            scope_index = variable_list[i].scope_index;
            offset = 0;
        }
        if (variable_list[i].modifier & STACK) {
            variable_list[i].offset = offset;
            offset += variable_list[i].size;
        }
    }

    int error = 0;
    for (int i = 0; i < variable_list_length; i++) {
        // Check for name clashing:
        for (int j = i + 1; j < variable_list_length; j++) {
            if ((variable_list[i].scope_index != variable_list[j].scope_index) && variable_list[i].scope_index != -1 && variable_list[j].scope_index != -1) continue;
            if (strcmp(variable_list[i].name, variable_list[j].name) == 0) {
                log_msg(LP_ERROR, "\"%s\" - Clashing variable name \"%s\" [%s:%d]", 
                    source_identifier, variable_list[i].name, __FILE__, __LINE__
                );
                for (int k = 0; k < parser_root_count; k++) {
                    if (show_error_in_syntax(variable_list[i].token, parse[k])) {
                        printf("| ... |\n");
                    }
                    show_error_in_syntax(variable_list[j].token, parse[k]);
                }
                error = 1;
            }
        }

        // check for valid configuration
        if (variable_list[i].size <= 0) {
            log_msg(LP_ERROR, "\"%s\" - Invalid variable size: size may not be zero or negative, got %d [%s:%d]", source_identifier, variable_list[i].size, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(variable_list[i].token, parse[k]);
            }
            putchar('\n');
            error = 1;
        }
        if (variable_list[i].size > 0x0400) {
            log_msg(LP_ERROR, "\"%s\" - Extremely large variable \"%s\" with size %d [%s:%d]", source_identifier, variable_list[i].name, variable_list[i].size, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(variable_list[i].token, parse[k]);
            }
            putchar('\n');
            error = 1;
        }
        int modifier_value = (variable_list[i].modifier & (STACK | STATIC | REGISTER | TEMP));
        if ((modifier_value & (modifier_value - 1))) {
            log_msg(LP_ERROR, "\"%s\" - Variable \"%s\" may only use at most one (1) of the following modifiers at once: <stack | static | register | temp> [%s:%d]", source_identifier, variable_list[i].name, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(variable_list[i].token, parse[k]);
            }
            putchar('\n');
            error = 1;
        }
        if (!modifier_value) {
            log_msg(LP_ERROR, "\"%s\" - Variable \"%s\" must declare storage type by using one (1) of the following modifiers: <stack | static | register | temp> [%s:%d]", source_identifier, variable_list[i].name, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(variable_list[i].token, parse[k]);
            }
            putchar('\n');
            error = 1;
        }
        if ((variable_list[i].modifier & (REGISTER | TEMP)) && variable_list[i].size != 2) {
            log_msg(LP_ERROR, "\"%s\" - Register and temp Variables may only be of size 2, got %d [%s:%d]", source_identifier, variable_list[i].size, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(variable_list[i].token, parse[k]);
            }
            putchar('\n');
            error = 1;
        }
        if ((variable_list[i].modifier & AT) && !(variable_list[i].modifier & STATIC)) {
            log_msg(LP_ERROR, "\"%s\" - Only static variables may use the 'at' modifier [%s:%d]", source_identifier, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(variable_list[i].token, parse[k]);
            }
            putchar('\n');
            error = 1;
        }
        if ((variable_list[i].modifier & AT) && (variable_list[i].modifier & PADALIGN)) {
            log_msg(LP_ERROR, "\"%s\" - 'padalign' may not be used together with 'at' modifier [%s:%d]", source_identifier, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(variable_list[i].token, parse[k]);
            }
            putchar('\n');
            error = 1;
        }
        if ((variable_list[i].modifier & STACK) && variable_list[i].scope_index == -1) {
            log_msg(LP_ERROR, "\"%s\" - 'stack' variable may not be used at global scope [%s:%d]", source_identifier, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(variable_list[i].token, parse[k]);
            }
            putchar('\n');
            error = 1;
        }
    }


    // Prepass, collecting all functions and their modifiers
    Function_t* function_list = NULL;
    int function_list_lenght = 0;
    int scope_index_ptr = -1;
    for (int i = 0; i < parser_root_count; i++) {
        ir_prepass_function(parse[i], &function_list, &function_list_lenght, &scope_index_ptr);
    }

    for (int i = 0; i < variable_list_length; i++) {
        int index = variable_list[i].scope_index;
        if (index >= function_list_lenght) {
            log_msg(LP_ERROR, "\"%s\" - scope index (%d) of variable (\"%s\") exceeds function count (%d) [%s:%d]", source_identifier, index, variable_list[i].name, function_list_lenght, __FILE__, __LINE__);
            #ifdef STACKTRACE_SAFEGUARD
                stacktrace_panic();
                stacktrace_free();
            #endif
            return NULL;
        }
        if ((variable_list[i].modifier & STACK) && !(variable_list[i].modifier & REGISTER)) {
            if (function_list[index].stack_allocation < variable_list[i].offset + variable_list[i].size) {
                function_list[index].stack_allocation = variable_list[i].offset + variable_list[i].size;
            }
        }
    }

    for (int i = 0; i < function_list_lenght; i++) {
        // Check for name clashing:
        for (int j = i + 1; j < function_list_lenght; j++) {
            if (strcmp(function_list[i].name, function_list[j].name) == 0) {
                log_msg(LP_ERROR, "\"%s\" - Clashing function name \"%s\" [%s:%d]", 
                    source_identifier, function_list[i].name, __FILE__, __LINE__
                );
                for (int k = 0; k < parser_root_count; k++) {
                    if (show_error_in_syntax(function_list[i].token, parse[k])) {
                        printf("| ... |\n");
                    }
                    show_error_in_syntax(function_list[j].token, parse[k]);
                }
                error = 1;
            }

            if (function_list[i].interrupt != -1 && function_list[i].interrupt == function_list[j].interrupt) {
                log_msg(LP_ERROR, "\"%s\" - Two functions sharing the same interrupt vector table enty at 0x%.4x [%s:%d]", 
                    source_identifier, function_list[i].interrupt, __FILE__, __LINE__
                );
                for (int k = 0; k < parser_root_count; k++) {
                    if (show_error_in_syntax(function_list[i].token, parse[k])) {
                        printf("| ... |\n");
                    }
                    show_error_in_syntax(function_list[j].token, parse[k]);
                }
                error = 1;
            }
        }

        // check that it has at least one modifier
        if (function_list[i].modifier == 0) {
            log_msg(LP_WARNING, "\"%s\" - Function without any modifier should be declared naked [%s:%d]", source_identifier, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(function_list[i].token, parse[k]);
            }
        }

        // check that interrupt function are also declared atomic
        if (function_list[i].modifier & INTERRUPT) {
            if (!(function_list[i].modifier & ATOMIC)) {
                log_msg(LP_WARNING, "\"%s\" - Interrupt function should also be atomic [%s:%d]", source_identifier, __FILE__, __LINE__);
                for (int k = 0; k < parser_root_count; k++) {
                    show_error_in_syntax(function_list[i].token, parse[k]);
                }
            }
        }
        
        // check that functions declared as naked are not declared as anything else
        if ((function_list[i].modifier & NAKED) && (function_list[i].modifier & (ATOMIC | REENTRANT | PERILOGUE))) {
            log_msg(LP_ERROR, "\"%s\" - Naked function may not contain any of the following function modifiers: atomic, reentrant, perilogue [%s:%d]", source_identifier, __FILE__, __LINE__);
            for (int k = 0; k < parser_root_count; k++) {
                show_error_in_syntax(function_list[i].token, parse[k]);
            }
            error = 1;
        }
    }

    char sanitized_filename[128];
    strncpy(sanitized_filename, source_identifier, 128);
    for (unsigned long i = 0; i < strlen(sanitized_filename); i++) {
        if (sanitized_filename[i] == '/' || sanitized_filename[i] == '\\' || sanitized_filename[i] == '.') {
            sanitized_filename[i] = '_';
        }
    }

    CodeGen_t codegen = {
        .assembly = NULL, 
        .data = NULL, 
        .assembly_index = 0ULL, 
        .data_index = 0ULL, 
        .filename = sanitized_filename, 
        .allocated = 0, 
        .context = (CodeGenContext_t) {0}, 
        .tmp = 0
    };


    // TODO: We need a seperate recursive compiler pass, that JUST collects and defines the static variables. 
    // This here has to go...  
    ir_datagen(parse, &codegen, parser_root_count, variable_list, variable_list_length, function_list, function_list_lenght);

    if (error) {
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_free();
        #endif
        return NULL;
    }

    // So all offsets are stored, VLAs are tracked, type modifiers set, statics delegated and indexed, etc. required files, 
    

    for (int i = 0; i < function_list_lenght; i++) {
        log_msg(LP_INFO, "function[%d] - name:\"%s\", mod:0o%o, stack_allocation:%d, scope idx:%d", i, function_list[i].name, function_list[i].modifier, function_list[i].stack_allocation, function_list[i].scope_index);
    }
    
    for (int i = 0; i < variable_list_length; i++) {
        log_msg(LP_INFO, "variable[%d] - name:\"%s\", mod:0o%o, size:%d, offset:0x%.4x, scope idx:%d", i, variable_list[i].name, variable_list[i].modifier, variable_list[i].size, variable_list[i].offset, variable_list[i].scope_index);
    }

    // codegen
    ir_codegen(parse, &codegen, parser_root_count, variable_list, variable_list_length, function_list, function_list_lenght);
    if (!codegen.assembly) {
        log_msg(LP_ERROR, "\"%s\" - binary is NULL [%s:%d]", source_identifier, __FILE__, __LINE__);
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_free();
        #endif
        return NULL;
    }
    
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif

    // combine code and data segment and send it back
    char* combine = NULL;
    long combine_length = 0;
    combine = append_to_output_ext(combine, &combine_length, codegen.assembly, codegen.assembly ? strlen(codegen.assembly) : 0UL);
    combine = append_to_output_ext(combine, &combine_length, codegen.data, codegen.data ? strlen(codegen.data) : 0UL);
    free(codegen.assembly);
    free(codegen.data);
    return combine;
}

char* ir_compile_from_filename(const char* const filename, IRCompileOption_t options) {
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_mark("[%s:%d] char* ir_compile_from_filename(const char* const filename=%p, IRCompileOption_t options=0o%o)", __FILE__, __LINE__, filename, options);
    #endif
    long content_size;
    char* content = read_file(filename, &content_size);
    if (!content) {
        log_msg(LP_ERROR, "IR: read_file failed [%s:%d]", __FILE__, __LINE__);
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_free();
        #endif
        return NULL;
    }
    char* asm = ir_compile(content, content_size, filename, options);
    if (!asm) {
        log_msg(LP_ERROR, "IR: Compiler returned NULL [%s:%d]", __FILE__, __LINE__);
        #ifdef STACKTRACE_SAFEGUARD
            stacktrace_free();
        #endif
        return NULL;
    }
    #ifdef STACKTRACE_SAFEGUARD
        stacktrace_free();
    #endif
    return asm;
}
