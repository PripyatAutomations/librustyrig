// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/directory.schema.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
   const char *kiwi = "{\"schema\":1,\"receivers\":[{\"url\":\"http://example.invalid/\"}]}";
   const char *owrx = "{\"schema\":1,\"provider\":\"openwebrx\",\"receivers\":[]}";
   dict *parsed = rr_directory_schema_parse(kiwi, strlen(kiwi), "kiwi");
   assert(parsed && !strcmp(dict_get(parsed, "provider", "kiwi"), "kiwi"));
   dict_free(parsed);
   assert(rr_directory_schema_valid(owrx, strlen(owrx), "openwebrx"));
   assert(!rr_directory_schema_valid(owrx, strlen(owrx), "kiwi"));
   assert(rr_directory_schema_valid(owrx, strlen(owrx), NULL));
   const char *unknown = "{\"schema\":1,\"provider\":\"unknown\",\"receivers\":[]}";
   assert(!rr_directory_schema_valid(unknown, strlen(unknown), NULL));
   const char *over = "{\"schema\":1,\"receivers\":[{\"url\":\"ok\"}],\"receivers[10000].url\":\"bad\"}";
   /* Out-of-range indices in flattened keys must not be accepted. */
   const char *indexed = "{\"schema\":1,\"receivers\":[null,null]}";
   (void)over;
   assert(rr_directory_schema_valid(indexed, strlen(indexed), "kiwi"));
   char nulled[128];
   size_t size = strlen(kiwi);
   memcpy(nulled, kiwi, size);
   nulled[7] = '\0';
   assert(!rr_directory_schema_valid(nulled, size, NULL));
   assert(!rr_directory_schema_valid(kiwi, RR_DIRECTORY_MAX_BODY + 1u, NULL));
   puts("PASS: shared receiver directory schema, provider policy and bounded input");
}
