/* SPDX-License-Identifier: GPL-2.0-only
 * RustyScript time APIs use monotonic clocks and reload-scoped VM lifetime.
 */
#include <librustyrig/script.host.h>
#include <librustyaxe/event-bus.h>
#include <glib.h>
#include <assert.h>
#include <stdlib.h>

static gint64 number(rrscript_host_t *host, const char *expr) {
   char *value=NULL, *error=NULL, *end=NULL;
   gboolean ok=rrscript_host_console_eval(host,expr,&value,&error);
   if (!ok) g_error("%s: %s",expr,error ? error : "evaluation failed");
   assert(value);
   gint64 result=g_ascii_strtoll(value,&end,10);
   assert(end && !*end);
   g_free(value);
   g_free(error);
   return result;
}
int main(void) {
   event_init();
   rrscript_host_t *host=rrscript_host_open(NULL,true,NULL);
   assert(host);
   gint64 before=number(host,"time.monotonic()");
   gint64 system_before=number(host,"system.uptime()");
   gint64 script_before=number(host,"script.uptime()");
   assert(before>0 && system_before>=0 && script_before>=0);
   assert(number(host,"time.now()")>0);
   g_usleep(1100000);
   gint64 after=number(host,"time.monotonic()");
   assert(after>=before+1000);
   assert(number(host,"system.uptime()")>=system_before+1);
   assert(number(host,"script.uptime()")>=script_before+1);
   assert(rrscript_host_uptime_seconds(host)>=1);
   assert(rrscript_host_console_uptime_seconds(host)>=1);
   rrscript_host_close(host);
   return 0;
}
