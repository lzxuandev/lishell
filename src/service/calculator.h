#ifndef LISHELL_CALCULATOR_H
#define LISHELL_CALCULATOR_H

#include <stddef.h>

enum calculator_status {
    CALCULATOR_OK, CALCULATOR_INCOMPLETE, CALCULATOR_SYNTAX_ERROR, CALCULATOR_DIVISION_BY_ZERO,
    CALCULATOR_DOMAIN_ERROR, CALCULATOR_OVERFLOW, CALCULATOR_LIMIT_EXCEEDED
};

enum { CALCULATOR_MAX_LENGTH = 1024 };
enum calculator_status calculator_eval(const char *expression, double *result);
void calculator_format(double value, int precision, char *buffer, size_t size);

#endif
