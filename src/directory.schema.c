// SPDX-License-Identifier: GPL-2.0-only
/* One schema policy for server cache promotion and client snapshot import. */
#include <librustyrig/directory.schema.h>
#include <glib.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static bool known_provider(const char *name) {
   static const char *const names[] = {
      "kiwi", "openwebrx", "spyserver", "fmdx", "ubersdr",
      "sdrlist", "receiverbook", "sdrx", "cqdx", "rbkiwi"
   };
   for (size_t i = 0; i < G_N_ELEMENTS(names); i++)
      if (!strcmp(name, names[i])) return true;
   return false;
}

dict *rr_directory_schema_parse(const char *body, size_t size, const char *expected_provider) {
   if (!body || !size || size > RR_DIRECTORY_MAX_BODY ||
       memchr(body, '\0', size) || !g_utf8_validate(body, size, NULL))
      return NULL;
   const char *p = body;
   while ((size_t)(p - body) < size && g_ascii_isspace(*p)) p++;
   if ((size_t)(p - body) == size || *p != '{') return NULL;
   dict *parsed = json2dict(body);
   if (!parsed) return NULL;
   const char *provider = dict_get(parsed, "provider", "kiwi");
   bool valid = provider && known_provider(provider) &&
      (!expected_provider || !strcmp(provider, expected_provider)) &&
      dict_get_llong(parsed, "schema", -1) == 1 &&
      strstr(body, "\"receivers\"") != NULL;
   /* The flattened JSON parser reports each indexed member as
    * receivers[N].field. Reject any index outside the protocol limit. */
   const char *key;
   dict_value_t value;
   val_type_t type;
   int pos = 0;
   while (valid && (pos = dict_enumerate_typed(parsed, pos, &key, &value, &type)) >= 0) {
      if (strncmp(key, "receivers[", 10)) continue;
      const char *digits = key + 10;
      char *end = NULL;
      errno = 0;
      unsigned long index = strtoul(digits, &end, 10);
      if (errno || digits == end || *end != ']' ||
          (end[1] && end[1] != '.' && end[1] != '[') ||
          index >= RR_DIRECTORY_MAX_ROWS) valid = false;
   }
   if (!valid) {
      dict_free(parsed);
      return NULL;
   }
   return parsed;
}
bool rr_directory_schema_valid(const char *body, size_t size, const char *expected_provider) {
   dict *parsed = rr_directory_schema_parse(body, size, expected_provider);
   if (!parsed) return false;
   dict_free(parsed);
   return true;
}
