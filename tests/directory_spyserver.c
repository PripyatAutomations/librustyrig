// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/directory.normalize.h>
#include <librustyrig/directory.schema.h>
#include <glib.h>
#include <assert.h>
#include <string.h>
#include <stdio.h>
int main(void) {
   const char *input = "{\"servers\":[{\"streamingHost\":\"spy.example.invalid\","
                       "\"streamingPort\":5555,\"generalDescription\":\"A test\","
                       "\"fullControlAllowed\":true,\"online\":true,"
                       "\"antennaLocation\":{\"lat\":38.1,\"long\":-81.8}}]}";
   char *json = rr_directory_spyserver_normalize(input);
   assert(json && rr_directory_schema_valid(json, strlen(json), "spyserver"));
   assert(strstr(json, "spyserver://spy.example.invalid:5555"));
   assert(strstr(json, "\"ext_api\":1")); /* Public native RX candidate; server still controls access. */
   assert(strstr(json, "\"full_control_allowed\":true"));
   g_free(json);
   assert(!rr_directory_spyserver_normalize("{\"servers\":[{\"streamingHost\":\"x/bad\",\"streamingPort\":5555}]}"));
   puts("PASS: shared native SpyServer normalizer and no implicit API privilege");
}
