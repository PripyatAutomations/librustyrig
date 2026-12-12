// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/directory.normalize.h>
#include <librustyrig/directory.schema.h>
#include <glib.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static void check(const char *provider, const char *raw, const char *expected) {
   char *out=rr_directory_public_normalize(provider, raw);
   assert(out && rr_directory_schema_valid(out,strlen(out),provider));
   assert(strstr(out,expected));
   g_free(out);
}
int main(void) {
   check("fmdx","{\"dataset\":[{\"url\":\"https://fm.invalid/\",\"status\":1,\"name\":\"FM\"}]}", "\"driver\":\"fmdx\"");
   check("ubersdr","{\"instances\":[{\"host\":\"uber.invalid\",\"port\":8000,\"name\":\"Uber\"}]}", "\"driver\":\"ubersdr\"");
   check("ubersdr","{\"instances\":[{\"host\":\"offline.invalid\",\"is_online\":false}]}", "\"offline\":true");
   check("sdrlist","[{\"hostname\":\"sdr.invalid\",\"port\":8000,\"software\":\"NovaSDR\"}]", "\"driver\":\"novasdr\"");
   check("sdrx","[{\"host\":\"sdr.invalid\",\"port\":8000,\"protocol\":\"spyserver\"}]", "\"ext_api\":0");
   assert(!rr_directory_public_normalize("invalid","{\"dataset\":[]}"));
   assert(!rr_directory_public_normalize("fmdx","{}"));
   assert(!rr_directory_public_normalize("sdrlist","[]"));
   puts("PASS: shared public receiver normalizers and reject-invalid behavior");
}
