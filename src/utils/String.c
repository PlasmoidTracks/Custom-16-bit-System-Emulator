#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>

#include "utils/ExtendedTypes.h"
#include "utils/String.h"


int contains(const char character, const char* const matches) {
    if (!matches) {return 1;}
    int index = 0;
    while (matches[index] != '\0') {
        if (character == matches[index]) {
            return 1;
        }
        index ++;
    }
    return 0;
}


void format_fint_to_string(char* const buf, fint16_t value) {
    if (value == 0x8000) {
        sprintf(buf, "-0");
        return;
    }

    sprintf(buf, "%lld", long_long_from_fi16(value));
}


void format_float_to_scientific_notation(char* const buffer, float value) {
    if (value == 0.0) {
        sprintf(buffer, "0.0");
        return;
    }
    if (isinf(value)) {
        sprintf(buffer, "inf");
        return;
    }
    int power = 0;
    while (fabsf(value) > 10.0) {
        power ++;
        value /= 10.0;
    }
    while (fabsf(value) < 1.0) {
        power --;
        value *= 10.0;
    }
    if (power == 0) {
        sprintf(buffer, "%1.10f", value);
        return;
    }
    sprintf(buffer, "%1.5f*10^%d", value, power);
}

// TODO: Add "ignore_string_literals" as an optional parameter
char** split(const char* string, const char* const separators, const char* const preserved_separators) {
    int capacity = 10;
    char** splits = calloc(capacity, sizeof(char*));
    int count = 0;

    int i = 0;
    int word_start = -1;
    int inside_quotes = 0;

    while (string[i] != '\0') {
        if (string[i] == '"') {
            if (!inside_quotes) {
                // Close the previous word if it exists
                if (word_start != -1) {
                    int word_len = i - word_start;
                    if (word_len > 0) {
                        char* word = calloc(word_len + 1, sizeof(char));
                        memcpy(word, &string[word_start], word_len);
                        word[word_len] = '\0';
                        if (count >= capacity - 1) {
                            capacity *= 2;
                            splits = realloc(splits, sizeof(char*) * capacity);
                        }
                        splits[count++] = word;
                    }
                    word_start = -1;
                }
        
                inside_quotes = 1;
                word_start = i;  // Start of quoted string
            } else {
                inside_quotes = 0;
                int word_len = i - word_start + 1;
                char* word = calloc(word_len + 1, sizeof(char));
                memcpy(word, &string[word_start], word_len);
                word[word_len] = '\0';
        
                if (count >= capacity - 1) {
                    capacity *= 2;
                    splits = realloc(splits, sizeof(char*) * capacity);
                }
                splits[count++] = word;
                word_start = -1;
            }
            i++;
            continue;
        }

        if (!inside_quotes && (contains(string[i], separators))) {
            if (word_start != -1) {
                int word_len = i - word_start;
                char* word = calloc(word_len + 1, sizeof(char));
                memcpy(word, &string[word_start], word_len);
                word[word_len] = '\0';

                if (count >= capacity - 1) {
                    capacity *= 2;
                    splits = realloc(splits, sizeof(char*) * capacity);
                }
                splits[count++] = word;
                word_start = -1;
            }

            if (contains(string[i], preserved_separators)) {
                char* sep = malloc(2);
                sep[0] = string[i];
                sep[1] = '\0';
                if (count >= capacity - 1) {
                    capacity *= 2;
                    splits = realloc(splits, sizeof(char*) * capacity);
                }
                splits[count++] = sep;
            }
        } else {
            if (word_start == -1) word_start = i;
        }

        i++;
    }

    if (word_start != -1) {
        int word_len = i - word_start;
        char* word = malloc(word_len + 1);
        memcpy(word, &string[word_start], word_len);
        word[word_len] = '\0';
        if (count >= capacity - 1) {
            capacity *= 2;
            splits = realloc(splits, sizeof(char*) * capacity);
        }
        splits[count++] = word;
    }

    splits[count] = NULL;
    return splits;
}

int string_is_numeral(const char text[]) {
    int index = 0;
    if (text[0] == '-') {
        index ++;
        while (text[index]) {
            if (text[index] < '0' || text[index] > '9') return 0;
            index ++;
        }
        return index > 1;
    }
    while (text[index]) {
        if (text[index] < '0' || text[index] > '9') return 0;
        index ++;
    }
    return 1;
}

int string_is_hex_numeral(const char text[]) {
    int index = 0;
    if (text[0] == '-') {index ++;}
    while (text[index]) {
        if (text[index] < '0' || text[index] > '9') {
            if (text[index] < 'a' || text[index] > 'f') {
                if (text[index] < 'A' || text[index] > 'F') {
                    return 0;
                }
            }
        }
        index ++;
    }
    return 1;
}

int string_is_float(const char text[]) {
    int index = 0;
    int point_count = 0;
    int has_number = 0;
    if (!text || !text[0]) return 0;
    if (text[0] == '-') {index ++;}
    if (!text[index]) return 0;
    while (text[index]) {
        if (text[index] == '.') {
            point_count ++;
            if (point_count > 1) return 0;
        }
        else if (text[index] < '0' || text[index] > '9') {
            return 0;
        } else {
            has_number = 1;
        }
        index ++;
    }
    return has_number;
}

int string_is_asm_immediate(const char text[]) {
    int length = strlen(text);
    if (length < 1) {return 0;}
    if (string_is_numeral(&text[0])) return 1;
    if (length > 1 && text[0] == '$' && string_is_hex_numeral(&text[1])) return 1;
    if (length > 1 && text[0] == 'f' && string_is_float(&text[1])) return 1;
    if (length > 1 && text[0] == 'd' && string_is_float(&text[1])) return 1;
    if (length > 1 && text[0] == 'l' && string_is_numeral(&text[1])) return 1;
    if (length > 1 && text[0] == 'i' && string_is_numeral(&text[1])) return 1;
    if (text[0] == '0') {
        if (length > 2 && (text[1] == 'x') && string_is_hex_numeral(&text[2])) return 1;
        if (length > 2 && (text[1] == 'o' || text[1] == 'b') && string_is_numeral(&text[2])) return 1;
    }
    if (length > 2 && text[0] == '\'' && text[2] == '\'') return 1;
    return 0;
}

int string_is_immediate(const char text[]) {
    int length = strlen(text);
    if (length < 1) {return 0;}
    //log_msg(LP_CRITICAL, "TEST %s", text);
    if (string_is_numeral(text)) return 1;
    if (string_is_float(text)) return 1;
    //if (text[0] == '$' && string_is_hex_numeral(&text[1])) return 1;
    if (length > 1 && text[0] == '$' && string_is_hex_numeral(&text[1])) return 1;
    if (length > 1 && text[0] == 'f' && string_is_float(&text[1])) return 1;
    if (length > 1 && text[0] == 'd' && string_is_float(&text[1])) return 1;
    if (length > 1 && text[0] == 'i' && string_is_numeral(&text[1])) return 1;
    if (length > 1 && text[0] == 'l' && string_is_numeral(&text[1])) return 1;
    if (text[0] == '0') {
        if (length > 2 && (text[1] == 'x') && string_is_hex_numeral(&text[2])) return 1;
        if (length > 2 && (text[1] == 'o' || text[1] == 'b') && string_is_numeral(&text[2])) return 1;
    }
    return 0;
}

int string_is_string(const char text[]) {
    if (strlen(text) < 1) {return 0;}
    if (text[0] == '\"' && text[strlen(text) - 1] == '\"') return 1;
    return 0;
}

int parse_immediate(const char text[]) {
    int length = strlen(text);
    if (length < 1) {return 0;}
    if (text[0] == '$') {
        return strtol(&text[1], NULL, 16);
    }
    if (text[0] == 'f') {
        return f16_from_float(strtof(&text[1], NULL));
    }
    if (text[0] == 'd') {
        return bf16_from_float(strtof(&text[1], NULL));
    }
    if (text[0] == 'l') {
        float value = strtof(&text[1], NULL);
        if (value == -0.0) {
            return 0x8000;
        }
        return fi16_from_long_long((int64_t) value);
    }
    if (text[0] == 'i') {
        return strtol(&text[1], NULL, 10);
    }
    if (length > 1 && text[0] == '0') {
        if (text[1] == 'x') {
            return strtol(&text[2], NULL, 16);
        } 
        if (text[1] == 'o') {
            return strtol(&text[2], NULL, 8);
        } 
        if (text[1] == 'b') {
            return strtol(&text[2], NULL, 2);
        }
    }
    if (length > 2 && text[0] == '\'' && text[2] == '\'') {
        return (int) text[1];
    }
    return strtol(&text[0], NULL, 10);;
}

#define optional

// Returns a NULL terminated list of 16-bit words that together form the arbitrary long hex integer by LSB
uint16_t* parse_arbitrary_large_value(const char text[], optional int* word_count) {
    int length = strlen(text);
    if (length < 1) {return NULL;}

    int parsed_value = parse_immediate(text);
    if ((unsigned) parsed_value <= 0xffff || (!(parsed_value & ~0xffff) && parsed_value < 0 && parsed_value >= -(0x8000))) {
        uint16_t* word = calloc(1, sizeof(uint16_t));  // last entry is NULL
        word[0] = parsed_value;
        if (word_count) {*word_count = 1;}
        return word;
    }

    int offset = 0;
    //if (text[0] == '$' && string_is_hex_numeral(&text[1])) return 1;
    if (length > 1 && text[0] == '$' && string_is_hex_numeral(&text[1])) {
        offset = 1;
    }
    else if (text[0] == '0') {
        if (length > 2 && (text[1] == 'x') && string_is_hex_numeral(&text[2])) {
            offset = 2;
        }
    } else {
        return NULL;
    }

    int count = (strlen(text) - offset + 3) / 4;
    if (word_count) {*word_count = count;}

    uint16_t* word = calloc(count, sizeof(uint16_t));  // last entry is NULL

    for (int i = 0; i < count; i++) {
        char tmp[6];
        int index = strlen(text) - (i + 1) * 4;
        //log_msg(LP_DEBUG, "index: %d", index);
        char c1 = (index + 0 >= offset) ? text[index + 0] : '0';
        char c2 = (index + 1 >= offset) ? text[index + 1] : '0';
        char c3 = (index + 2 >= offset) ? text[index + 2] : '0';
        char c4 = (index + 3 >= offset) ? text[index + 3] : '0';
        snprintf(tmp, 6, "$%c%c%c%c", c1, c2, c3, c4);
        uint16_t value = parse_immediate(tmp);
        word[i] = value;
    }

    return word;
}

char* append_to_output_ext(char* output, long* const length, const char* const text, int text_len) {
    if (!text) {return output;}
    if (text_len <= 0) text_len = strlen(text);
    
    long current_len = *length;
    long new_len = current_len + text_len;

    output = realloc(output, new_len + 1);  // +1 for null terminator
    memcpy(output + current_len, text, text_len);
    output[new_len] = '\0';

    *length = new_len;
    return output;
}

char* append_filename_ext(char* filename, const char* const text, int text_len) {
    if (text_len <= 0) text_len = strlen(text);
    
    long current_len = strlen(filename);
    long new_len = current_len + text_len;

    filename = realloc(filename, new_len + 1);  // +1 for null terminator
    memcpy(filename + current_len, text, text_len);
    filename[new_len] = '\0';

    return filename;
}

