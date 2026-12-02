#pragma once

#include "solar_os_email.h"

/* Render a writable RFC 5322 message in place and return owned display text. */
esp_err_t solar_os_email_mime_render(char *raw, size_t length, bool partial,
                                     solar_os_email_body_t *body);
void solar_os_email_header(const char *headers, size_t length, const char *name,
                           char *out, size_t capacity);
size_t solar_os_email_base64(const void *input, size_t length, char *output);
