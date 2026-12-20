#include "calculator.h"

#include <ctype.h>
#include <glib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

struct parser
{
    const char *at;
    enum calculator_status error;
    unsigned tokens;
};

static double expression(struct parser *parser, unsigned depth);
static double unary(struct parser *parser, unsigned depth);

static void space(struct parser *parser)
{
    while (isspace((unsigned char)*parser->at)) parser->at++;
}

static int token(struct parser *parser)
{
    if (++parser->tokens > 256) parser->error = CALCULATOR_LIMIT_EXCEEDED;
    return !parser->error;
}

static int take(struct parser *parser, char ch)
{
    space(parser);
    if (parser->error || *parser->at != ch) return 0;
    parser->at++;
    return token(parser);
}

static double fail(struct parser *parser, enum calculator_status error)
{
    if (!parser->error) parser->error = error;
    return 0;
}

static double checked(struct parser *parser, double result)
{
    if (isnan(result)) return fail(parser, CALCULATOR_DOMAIN_ERROR);
    if (!isfinite(result)) return fail(parser, CALCULATOR_OVERFLOW);
    return result;
}

static double read_number(struct parser *parser)
{
    const char *start = parser->at, *p = start;
    while (isdigit((unsigned char)*p)) p++;
    int digits = p != start;
    if (*p == '.') {
        const char *fraction = ++p;
        while (isdigit((unsigned char)*p)) p++;
        digits |= p != fraction;
    }
    if (!digits) return fail(parser, *p ? CALCULATOR_SYNTAX_ERROR : CALCULATOR_INCOMPLETE);
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        const char *exponent = p;
        while (isdigit((unsigned char)*p)) p++;
        if (p == exponent) return fail(parser, *p ? CALCULATOR_SYNTAX_ERROR : CALCULATOR_INCOMPLETE);
    }
    char *end;
    double value = g_ascii_strtod(start, &end);
    if (end != p) return fail(parser, CALCULATOR_SYNTAX_ERROR);
    parser->at = p;
    return checked(parser, value);
}

static int matches(const char *name, size_t len, const char *other)
{
    return strlen(other) == len && !strncmp(name, other, len);
}

static double read_name(struct parser *parser, unsigned depth)
{
    const char *name = parser->at;
    while (isalnum((unsigned char)*parser->at) || *parser->at == '_') parser->at++;
    size_t len = parser->at - name;
    if (matches(name, len, "pi")) return 3.14159265358979323846;
    if (matches(name, len, "e")) return 2.71828182845904523536;

    const struct { const char *name; double (*fn)(double); } functions[] = {
        {"sqrt", sqrt}, {"abs", fabs}, {"sin", sin}, {"cos", cos}, {"tan", tan},
        {"asin", asin}, {"acos", acos}, {"atan", atan}, {"log", log10}, {"ln", log},
        {"exp", exp}, {"floor", floor}, {"ceil", ceil}, {"round", round}
    };
    space(parser);
    int prefix = 0;
    for (size_t i = 0; i < sizeof(functions) / sizeof(*functions); i++) {
        const char *label = functions[i].name;
        if (!matches(name, len, label)) {
            if (len < strlen(label) && !strncmp(name, label, len)) prefix = 1;
            continue;
        }
        if (!take(parser, '(')) return fail(parser, *parser->at ? CALCULATOR_SYNTAX_ERROR : CALCULATOR_INCOMPLETE);
        double input = expression(parser, depth + 1);
        if (!take(parser, ')')) return fail(parser, *parser->at ? CALCULATOR_SYNTAX_ERROR : CALCULATOR_INCOMPLETE);
        if ((functions[i].fn == sqrt && input < 0) || ((functions[i].fn == log10 || functions[i].fn == log) && input <= 0)) {
            return fail(parser, CALCULATOR_DOMAIN_ERROR);
        }
        return checked(parser, functions[i].fn(input));
    }
    return fail(parser, !*parser->at && prefix ? CALCULATOR_INCOMPLETE : CALCULATOR_SYNTAX_ERROR);
}

static double primary(struct parser *parser, unsigned depth)
{
    if (take(parser, '(')) {
        double value = expression(parser, depth + 1);
        if (!take(parser, ')')) return fail(parser, *parser->at ? CALCULATOR_SYNTAX_ERROR : CALCULATOR_INCOMPLETE);
        return value;
    }
    if (!*parser->at) return fail(parser, CALCULATOR_INCOMPLETE);
    if (!token(parser)) return 0;
    if (isdigit((unsigned char)*parser->at) || *parser->at == '.') return read_number(parser);
    if (isalpha((unsigned char)*parser->at)) return read_name(parser, depth);
    return fail(parser, CALCULATOR_SYNTAX_ERROR);
}

static double unary(struct parser *parser, unsigned depth)
{
    if (parser->error || depth > 48) return fail(parser, CALCULATOR_LIMIT_EXCEEDED);
    if (take(parser, '+')) return unary(parser, depth + 1);
    if (take(parser, '-')) return -unary(parser, depth + 1);
    double value = primary(parser, depth);
    while (take(parser, '%')) value /= 100;
    if (take(parser, '^')) {
        double exponent = unary(parser, depth + 1);
        if (value == 0 && exponent < 0) return fail(parser, CALCULATOR_DIVISION_BY_ZERO);
        return checked(parser, pow(value, exponent));
    }
    return value;
}

static double product(struct parser *parser, unsigned depth)
{
    double value = unary(parser, depth);
    for (;;) {
        if (take(parser, '*')) value = checked(parser, value * unary(parser, depth));
        else if (take(parser, '/')) {
            double divisor = unary(parser, depth);
            if (divisor == 0) return fail(parser, CALCULATOR_DIVISION_BY_ZERO);
            value = checked(parser, value / divisor);
        } else return value;
    }
}

static double expression(struct parser *parser, unsigned depth)
{
    double value = product(parser, depth);
    for (;;) {
        if (take(parser, '+')) value = checked(parser, value + product(parser, depth));
        else if (take(parser, '-')) value = checked(parser, value - product(parser, depth));
        else return value;
    }
}

enum calculator_status calculator_eval(const char *input, double *result)
{
    size_t len = 0;
    while (len <= CALCULATOR_MAX_LENGTH && input[len]) len++;
    if (len > CALCULATOR_MAX_LENGTH) return CALCULATOR_LIMIT_EXCEEDED;
    struct parser parser = {.at = input};
    double value = expression(&parser, 0);
    space(&parser);
    if (parser.error) return parser.error;
    if (*parser.at) return CALCULATOR_SYNTAX_ERROR;
    *result = value;
    return CALCULATOR_OK;
}

void calculator_format(double value, int precision, char *buffer, size_t size)
{
    char format[24];
    snprintf(format, sizeof(format), "%%.%dg", precision);
    g_ascii_formatd(buffer, size, format, value == 0 ? 0 : value);
}
