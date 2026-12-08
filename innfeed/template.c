/* Handling of address templates used by imapfeed. */

#include "portable/system.h"

#include "template.h"


struct address_template_conversion {
    const char *end;
    size_t precision;
    bool limited;
};


/* Parse a %s conversion with an optional numeric precision. */
static bool
addressTemplateConversion(const char *format,
                          struct address_template_conversion *conversion)
{
    const char *p = format + 1;
    size_t precision = 0;

    if (*p == 's') {
        conversion->end = p + 1;
        conversion->limited = false;
        return true;
    }
    if (*p++ != '.')
        return false;
    while (*p >= '0' && *p <= '9') {
        unsigned int digit = *p++ - '0';

        if (precision > ((size_t) -1 - digit) / 10)
            return false;
        precision = precision * 10 + digit;
    }
    if (*p != 's')
        return false;
    conversion->end = p + 1;
    conversion->precision = precision;
    conversion->limited = true;
    return true;
}


/* Check a fixed template or one string conversion, allowing %% escapes. */
bool
addressTemplateValid(const char *format)
{
    bool found = false;

    if (format == NULL)
        return false;
    while (*format != '\0') {
        struct address_template_conversion conversion;

        if (*format != '%') {
            format++;
            continue;
        }
        if (format[1] == '%') {
            format += 2;
            continue;
        }
        if (found || !addressTemplateConversion(format, &conversion))
            return false;
        found = true;
        format = conversion.end;
    }
    return true;
}


/* Expand a validated address template with snprintf-compatible truncation. */
size_t
addressTemplateFormat(char *buffer, size_t size, const char *format,
                      const char *value)
{
    size_t length = 0;

    while (*format != '\0') {
        struct address_template_conversion conversion;
        const char *text;
        size_t text_length;
        char literal[2];

        if (format[0] == '%' && format[1] != '%') {
            if (!addressTemplateConversion(format, &conversion)) {
                if (size > 0)
                    buffer[0] = '\0';
                return 0;
            }
            text = value;
            text_length = strlen(value);
            if (conversion.limited && text_length > conversion.precision)
                text_length = conversion.precision;
            format = conversion.end;
        } else {
            if (format[0] == '%' && format[1] == '%')
                format++;
            literal[0] = *format++;
            literal[1] = '\0';
            text = literal;
            text_length = 1;
        }
        if (length < size) {
            size_t available = size - length - 1;
            size_t copy = (text_length < available) ? text_length : available;

            memcpy(buffer + length, text, copy);
        }
        length += text_length;
    }
    if (size > 0)
        buffer[(length < size) ? length : size - 1] = '\0';
    return length;
}
