#ifndef PD_JSON_H
#define PD_JSON_H
#include <stddef.h>
typedef enum { J_OBJECT, J_ARRAY, J_STRING, J_NUMBER, J_BOOL, J_NULL } JType;
typedef struct { int start, end, next, count; JType type; } JToken;
typedef struct { const char *text; JToken *tokens; int count, capacity; } Json;
int j_parse(Json *doc, const char *text, size_t length);
void j_free(Json *doc);
int j_get(const Json *doc, int object, const char *key);
int j_at(const Json *doc, int array, int index);
int j_equal(const Json *doc, int token, const char *value);
int j_string(const Json *doc, int token, char *output, size_t size);
int j_bool(const Json *doc, int token, int *output);
int j_number(const Json *doc, int token, double *output);
#endif
