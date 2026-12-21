// SPDX-License-Identifier: GPL-2.0-only
/* Shared SDR public-feed normalizers. No fetches, probes or local cache IO. */
#include <librustyrig/directory.normalize.h>
#include <librustyrig/directory.schema.h>
#include <librustyaxe/json.h>
#include <librustyaxe/core.h>
#include <glib.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#define MAX_BODY RR_DIRECTORY_MAX_BODY

static bool receiver_url(const char *url) {
   if (!url || strlen(url)>511) return false;
   GUri *uri=g_uri_parse(url,G_URI_FLAGS_NONE,NULL);
   if (!uri) return false;
   const char *host=g_uri_get_host(uri),*scheme=g_uri_get_scheme(uri),*path=g_uri_get_path(uri);
   bool okay=host && *host && strlen(host)<=253 &&
      strspn(host,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")==strlen(host) &&
      scheme && (!strcmp(scheme,"http") || !strcmp(scheme,"https")) &&
      !g_uri_get_userinfo(uri) && !g_uri_get_fragment(uri) && !g_uri_get_query(uri) &&
      (!path || !*path || !strcmp(path,"/"));
   g_uri_unref(uri);
   return okay;
}
static const char *field(dict *d,const char *prefix,const char *name,const char *fallback) {
   char key[128];
   g_snprintf(key,sizeof(key),"%s.%s",prefix,name);
   return dict_get(d,key,fallback);
}
static long long number(dict *d,const char *prefix,const char *name,long long fallback) {
   char key[128];
   g_snprintf(key,sizeof(key),"%s.%s",prefix,name);
   return dict_get_llong(d,key,fallback);
}
static bool present(dict *d,const char *prefix,const char *name) {
   char key[128];
   g_snprintf(key,sizeof(key),"%s.%s",prefix,name);
   return dict_get_type(d,key)!=VAL_END;
}
/* Receiverbook's open-source map.ejs embeds a single JSON array of the
 * online entries. One daily map request retrieves the whole list without
 * crawling pages or contacting any receiver. Reject unexpected HTML safely.
 * See github.com/jketterl/receiverbook/views/map.ejs. */
static char *receiverbook_json(const char *html) {
   const char *mark=strstr(html,"var receivers = ");
   if (!mark) return NULL;
   const char *p=mark+strlen("var receivers = ");
   while (g_ascii_isspace(*p)) ++p;
   if (*p!='[') return NULL;
   const char *start=p;
   unsigned depth=0;
   bool quoted=false,escape=false;
   for (;*p;++p) {
      if (quoted) {
         if (escape) escape=false;
         else if (*p=='\\') escape=true;
         else if (*p=='"') quoted=false;
      } else if (*p=='"') quoted=true;
      else if (*p=='[' || *p=='{') ++depth;
      else if (*p==']' || *p=='}') {
         if (!depth) return NULL;
         if (--depth==0) return g_strdup_printf("{\"items\":%.*s}",(int)(p+1-start),start);
      }
   }
   return NULL;
}
/* json_escape() includes surrounding JSON quotes. The legacy registry
 * formatters already supply those quotes around each %s placeholder.
 * Remove just the wrapper, keeping the JSON-escaped inner bytes. */
static char *directory_json_fragment(const char *value) {
   char *quoted = json_escape(value);
   if (!quoted) return NULL;
   size_t len = strlen(quoted);
   if (len < 2 || quoted[0] != '"' || quoted[len - 1] != '"') {
      free(quoted);
      return NULL;
   }
   memmove(quoted, quoted + 1, len - 2);
   quoted[len - 2] = '\0';
   return quoted;
}

static char *normalize_receiverbook(const char *html, bool kiwi) {
   char *json=receiverbook_json(html);
   if (!json) return NULL;
   dict *d=json2dict(json);
   g_free(json);
   if (!d || (!present(d,"items[0]","url") &&
              !present(d,"items[0].receivers[0]","url"))) {
      if (d) dict_free(d);
      return NULL;
   }
   GString *out=g_string_new(kiwi ? "{\"schema\":1,\"provider\":\"rbkiwi\",\"receivers\":[" : "{\"schema\":1,\"provider\":\"receiverbook\",\"receivers\":[");
   unsigned added=0;
   for (unsigned i=0;i<10000 && out->len<MAX_BODY;++i) {
      char base[48];
      g_snprintf(base,sizeof(base),"items[%u]",i);
      if (!present(d,base,"url") && !present(d,base,"receivers[0].url")) break;
      bool grouped=present(d,base,"receivers[0].url");
      const char *station=field(d,base,"label","OpenWebRX");
      for (unsigned j=0;j<(grouped?128u:1u);++j) {
         char prefix[96];
         if (grouped) g_snprintf(prefix,sizeof(prefix),"%s.receivers[%u]",base,j);
         else g_strlcpy(prefix,base,sizeof(prefix));
         if (!present(d,prefix,"url")) break;
         const char *url=field(d,prefix,"url","");
         if (!receiver_url(url)) continue;
         const char *label=field(d,prefix,"label",station);
         const char *version=field(d,prefix,"version","");
         if (strlen(label)>512 || strlen(version)>128) continue;
         char *u=directory_json_fragment(url),*n=directory_json_fragment(label),*v=directory_json_fragment(version);
         if (u && n && v) {
            g_string_append_printf(out,
               "%s{\"url\":\"%s\",\"driver\":\"%s\","
               "\"name\":\"%s\",\"description\":\"%s %s\","
               "\"ext_api\":1,\"offline\":false}",added?",":"",u,kiwi?"kiwi":"openwebrx",n,kiwi?"KiwiSDR":"OpenWebRX",v);
            ++added;
         }
         free(u);free(n);free(v);
      }
   }
   dict_free(d);
   g_string_append(out,"]}");
   if (!added || out->len>MAX_BODY) {
      g_string_free(out,TRUE);
      return NULL;
   }
   return g_string_free(out,FALSE);
}
/* CQDX's documented v1 envelope (https://cqdx.io/api/docs) republishes
 * the KiwiSDR public list every six hours.  Its user counts are snapshots.
 * Attribution is preserved in the provider, and duplicates merge by URL.
 * Do not query individual Kiwi stations or the protected origin directory. */
static char *normalize_cqdx(const char *raw) {
   dict *d=json2dict(raw);
   if (!d) return NULL;
   if (strcmp(dict_get(d,"source",""),"kiwisdr.com/public") ||
       dict_get_type(d,"updatedAt")==VAL_END ||
       !present(d,"receivers[0]","url")) {
          dict_free(d);
          return NULL;
       }
   long long updated= dict_get_llong(d,"updatedAt",0);
   if (updated<=0) {
      dict_free(d);
      return NULL;
   }
   GDateTime *asof_time=g_date_time_new_from_unix_utc(updated);
   char *asof=asof_time?g_date_time_format(asof_time,"%Y-%m-%d UTC"):NULL;
   if (asof_time)g_date_time_unref(asof_time);
   if (!asof) {
      dict_free(d);
      return NULL;
   }
   GString *out=g_string_new("{\"schema\":1,\"provider\":\"cqdx\",\"receivers\":[");
   unsigned added=0;
   for (unsigned i=0;i<10000 && out->len<MAX_BODY;i++) {
      char prefix[48];g_snprintf(prefix,sizeof(prefix),"receivers[%u]",i);
      if (!present(d,prefix,"url")) break;
      const char *url=field(d,prefix,"url","");
      const char *name=field(d,prefix,"name","");
      if (!receiver_url(url) || strlen(name)>512 || !*name) continue;
      long long low=number(d,prefix,"loKhz",-1),high=number(d,prefix,"hiKhz",-1);
      if (low<0 || high<=low || high>10000000) continue;
      double lat=0.,lon=0.;
      char key[80];
      g_snprintf(key,sizeof(key),"%s.lat",prefix);
      lat=dict_get_double(d,key,0.);
      g_snprintf(key,sizeof(key),"%s.lon",prefix);
      lon=dict_get_double(d,key,0.);
      if (!isfinite(lat)||!isfinite(lon)||lat < -90||lat > 90||lon < -180||lon > 180)continue;
      char *u=directory_json_fragment(url),*n=directory_json_fragment(name);
      if (u&&n) {
         g_string_append_printf(out,
            "%s{\"url\":\"%s\",\"name\":\"%s\",\"driver\":\"kiwi\","
            "\"description\":\"CQDX (cqdx.io) listing as of %s\","
            "\"bands\":[%lld,%lld],\"lat\":%.4f,\"lon\":%.4f,"
            "\"users\":%lld,\"users_max\":%lld,\"ext_api\":1,\"offline\":false}",
            added?",":"",u,n,asof,low*1000,high*1000,lat,lon,
            MAX(0,number(d,prefix,"users",0)),MAX(0,number(d,prefix,"usersMax",0)));
         added++;
      }
      free(u);free(n);
   }
   dict_free(d);g_free(asof);g_string_append(out,"]}");
   if (!added||out->len>MAX_BODY) {
      g_string_free(out,TRUE);
      return NULL;
   }
   return g_string_free(out,FALSE);
}
/* Experimental SDRx.io listing. Accept only explicit supported protocols
 * and public endpoints; a broken/unavailable feed never replaces cache. */
static char *normalize_sdrx(const char *raw) {
   const char *p=raw;
   while (g_ascii_isspace(*p)) ++p;
   char *wrapped=*p=='['?g_strdup_printf("{\"stations\":%s}",p):g_strdup(p);
   dict *d=json2dict(wrapped);
   g_free(wrapped);
   if (!d) return NULL;
   if (!present(d,"stations[0]","url") && !present(d,"stations[0]","host") &&
       !present(d,"stations[0]","hostname")) {
      dict_free(d);return NULL;
   }
   GString *out=g_string_new("{\"schema\":1,\"provider\":\"sdrx\",\"receivers\":[");
   unsigned added=0;
   for (unsigned i=0;i<10000 && out->len<MAX_BODY;i++) {
      char prefix[64];
      g_snprintf(prefix,sizeof(prefix),"stations[%u]",i);
      if (!present(d,prefix,"url") && !present(d,prefix,"host") &&
          !present(d,prefix,"hostname")) break;
      const char *protocol=field(d,prefix,"protocol",field(d,prefix,"type",""));
      const char *driver=NULL;
      if (!g_ascii_strcasecmp(protocol,"rtl_tcp") || !g_ascii_strcasecmp(protocol,"rtl-tcp"))
         driver="rtl_tcp";
      else if (!g_ascii_strcasecmp(protocol,"spyserver")) driver="spyserver";
      else if (!g_ascii_strcasecmp(protocol,"openwebrx")) driver="openwebrx";
      if (!driver) continue;
      const char *url=field(d,prefix,"url","");
      char *constructed=NULL;
      if (!*url) {
         const char *host=field(d,prefix,"host",field(d,prefix,"hostname",""));
         long long port=number(d,prefix,"port",0);
         if (port<1 || port>65535 || strlen(host)>253 ||
             strspn(host,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")!=strlen(host)) continue;
         constructed=g_strdup_printf("%s://%s:%lld",
            !strcmp(driver,"rtl_tcp")?"rtl_tcp":!strcmp(driver,"spyserver")?"spyserver":"http",host,port);
         url=constructed;
      }
      bool native=!strcmp(driver,"rtl_tcp") || !strcmp(driver,"spyserver");
      if (!(native?g_str_has_prefix(url,!strcmp(driver,"rtl_tcp")?"rtl_tcp://":"spyserver://"):
            receiver_url(url)) || strlen(url)>511) {
         g_free(constructed);continue;
      }
      const char *name=field(d,prefix,"name",field(d,prefix,"label","SDRx receiver"));
      if (strlen(name)>512) {
         g_free(constructed);
         continue;
      }
      char *u=directory_json_fragment(url),*n=directory_json_fragment(name);
      if (u && n) {
         g_string_append_printf(out,
            "%s{\"url\":\"%s\",\"driver\":\"%s\",\"name\":\"%s\","
            "\"description\":\"SDRx.io public listing\",\"ext_api\":%d}",
            added?",":"",u,driver,n,native?0:1);
         ++added;
      }
      free(u);free(n);g_free(constructed);
   }
   dict_free(d);
   g_string_append(out,"]}");
   if (!added || out->len>MAX_BODY) {
      g_string_free(out,TRUE);
      return NULL;
   }
   return g_string_free(out,FALSE);
}
char *rr_directory_public_normalize(const char *provider,const char *raw) {
   if (!provider || (strcmp(provider,"fmdx") && strcmp(provider,"ubersdr") &&
       strcmp(provider,"sdrlist") && strcmp(provider,"sdrx") &&
       strcmp(provider,"cqdx") && strcmp(provider,"receiverbook") &&
       strcmp(provider,"rbkiwi"))) return NULL;
   if (!raw || strlen(raw)>MAX_BODY) return NULL;
   if (!strcmp(provider,"receiverbook")) return normalize_receiverbook(raw,false);
   if (!strcmp(provider,"rbkiwi")) return normalize_receiverbook(raw,true);
   if (!strcmp(provider,"cqdx")) return normalize_cqdx(raw);
   if (!strcmp(provider,"sdrx")) return normalize_sdrx(raw);
   bool list=!strcmp(provider,"sdrlist");
   bool fm=!strcmp(provider,"fmdx");
   char *wrapped=list ? g_strdup_printf("{\"items\":%s}",raw) : g_strdup(raw);
   dict *d=json2dict(wrapped);
   g_free(wrapped);
   if (!d) {
      Log(LOG_WARN, "receiver.public", "Directory normalization failed: provider=%s invalid JSON", provider);
      return NULL;
   }
   const char *root=list ? "items" : fm ? "dataset" : "instances";
   char first[128]; g_snprintf(first,sizeof(first),"%s[0].%s",root,list?"hostname":fm?"url":"host");
   if (dict_get_type(d,first)==VAL_END && !list && !fm) {
      g_snprintf(first,sizeof(first),"%s[0].public_url",root);
   }
   if (dict_get_type(d,first)==VAL_END) {
      Log(LOG_WARN, "receiver.public", "Directory normalization failed: provider=%s missing expected field %s (empty or changed upstream schema)", provider, first);
      dict_free(d);
      return NULL; /* Empty, malformed or unexpected feeds retain last good cache. */
   }
   GString *out=g_string_new(NULL);
   g_string_append_printf(out,"{\"schema\":1,\"provider\":\"%s\",\"receivers\":[",provider);
   unsigned added=0;
   for (unsigned i=0; i<10000; ++i) {
      char prefix[64];
      g_snprintf(prefix,sizeof(prefix),"%s[%u]",root,i);
      const char *identity=field(d,prefix,list?"hostname":fm?"url":"host","");
      const char *published=list?"hostname":fm?"url":"public_url";
      if (!present(d,prefix,published) && !present(d,prefix,"host")) break;
      if (fm && number(d,prefix,"status",0)!=1) continue;
      char *constructed=NULL;
      const char *url=field(d,prefix,fm?"url":list?"hostname":"public_url","");
      if (list) {
         const char *host=identity;
         long long port=number(d,prefix,"port",80);
         if (port<1 || port>65535 || strlen(host)>253 ||
             strspn(host,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")!=strlen(host)) continue;
         constructed=g_strdup_printf("http://%s:%lld/",host,port);
         url=constructed;
      } else if (!*url) {
         const char *host=field(d,prefix,"host","");
         long long port=number(d,prefix,"port",0);
         bool secure=!strcmp(field(d,prefix,"tls","false"),"true");
         if (!*host || port<0 || port>65535 || strlen(host)>253 ||
             strspn(host,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")!=strlen(host)) continue;
         constructed=port?g_strdup_printf("%s://%s:%lld",secure?"https":"http",host,port)
                         :g_strdup_printf("%s://%s",secure?"https":"http",host);
         url=constructed;
      }
      if (!receiver_url(url)) {
         g_free(constructed);
         continue;
      }
      const char *name=field(d,prefix,"name",fm?"FM-DX":list?"SDR":"UberSDR");
      const char *loc=field(d,prefix,list?"location_city":fm?"city":"location","");
      const char *country=field(d,prefix,list?"location_country":fm?"countryName":"country_code","");
      const char *desc=field(d,prefix,list?"software":fm?"tuner":"callsign","");
      const char *grid=list?field(d,prefix,"grid_locator",""):"";
      if (strlen(name)>512 || strlen(loc)>512 || strlen(country)>128 || strlen(desc)>512 || strlen(grid)>64) {
         g_free(constructed); continue;
      }
      char *u=directory_json_fragment(url),*n=directory_json_fragment(name),*l=directory_json_fragment(loc),
           *c=directory_json_fragment(country),*v=directory_json_fragment(desc),*g=directory_json_fragment(grid);
      if (u && n && l && c && v && g) {
         bool native_nova=list && !g_ascii_strncasecmp(desc,"NovaSDR",7);
         const char *driver=list?(native_nova?"novasdr":"sdrlist"):provider;
         /* Flattened JSON retains Boolean types; dict_get() is not a
          * reliable way to read is_online:false as a text string. */
         char online_key[96];
         g_snprintf(online_key,sizeof(online_key),"%s.is_online",prefix);
         val_type_t online_type=dict_get_type(d,online_key);
         bool online=online_type==VAL_BOOL ? dict_get_bool(d,online_key,true) :
                      online_type==VAL_END ? true :
                      strcmp(dict_get(d,online_key,"true"),"false")!=0;
         const char *offline=(!fm && !list && !online)?"true":"false";
         g_string_append_printf(out,
            "%s{\"url\":\"%s\",\"name\":\"%s\",\"driver\":\"%s\","
            "\"loc\":\"%s\",\"country\":\"%s\",\"description\":\"%s\",\"grid\":\"%s\","
            "\"ext_api\":%d,\"offline\":%s,\"users\":%lld,\"users_max\":%lld}",
            added?",":"",u,n,driver,l,c,v,g,list?(native_nova?1:0):1,offline,
            MAX(0,number(d,prefix,"users",0)),MAX(0,number(d,prefix,"max_users",0)));
         added++;
      }
      free(u);free(n);free(l);free(c);free(v);free(g);
      g_free(constructed);
      if (out->len>MAX_BODY) break;
   }
   dict_free(d);
   g_string_append(out,"]}");
   if (!added || out->len>MAX_BODY) {
      Log(LOG_WARN, "receiver.public", "Directory normalization failed: provider=%s accepted=%u bytes=%zu", provider, added, out->len);
      g_string_free(out,TRUE);
      return NULL;
   }
   return g_string_free(out,FALSE);
}

char *rr_directory_receiverbook_openwebrx_normalize(const char *html) {
   if (!html || strlen(html) > RR_DIRECTORY_MAX_BODY) return NULL;
   GRegex *regex = g_regex_new("\\bvar\\s+receivers\\s*=\\s*(\\[.*?\\])\\s*;", G_REGEX_DOTALL, 0, NULL);
   GMatchInfo *match = NULL;
   char *array = NULL;
   if (regex && g_regex_match(regex, html, 0, &match)) {
      array = g_match_info_fetch(match, 1);
   }
   if (match) {
      g_match_info_free(match);
   }
   if (regex) {
      g_regex_unref(regex);
   }
   if (!array) {
      Log(LOG_WARN, "receiver.openwebrx", "Receiverbook normalization failed: expected embedded var receivers array not found");
      return NULL;
   }
   char *wrapped = g_strdup_printf("{\"sites\":%s}", array);
   g_free(array);
   dict *site = json2dict(wrapped);
   g_free(wrapped);
   if (!site) {
      Log(LOG_WARN, "receiver.openwebrx", "Receiverbook normalization failed: embedded receiver array is not valid JSON");
      return NULL;
   }
   GString *out = g_string_new("{\"schema\":1,\"provider\":\"openwebrx\",\"receivers\":[");
   unsigned count = 0;
   for (unsigned i = 0; i < 10000 && count < 10000; i++) {
      char prefix[48], key[144];
      g_snprintf(prefix, sizeof(prefix), "sites[%u]", i);
      g_snprintf(key, sizeof(key), "%s.label", prefix);
      if (dict_get_type(site, key) == VAL_END) {
         break;
      }
      char *loc = g_strdup(dict_get(site, key, ""));
      for (unsigned j = 0; j < 10000 && count < 10000; j++) {
         char rx[80];
         g_snprintf(rx, sizeof(rx), "%s.receivers[%u]", prefix, j);
         g_snprintf(key, sizeof(key), "%s.url", rx);
         if (dict_get_type(site, key) == VAL_END) {
            break;
         }
         const char *url = dict_get(site, key, "");
         GUri *uri = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
         const char *scheme = uri ? g_uri_get_scheme(uri) : NULL;
         bool allowed =
            uri && scheme && (!strcmp(scheme, "https") || !strcmp(scheme, "http")) && g_uri_get_host(uri) && !g_uri_get_userinfo(uri) && strlen(url) <= 1024;
         if (allowed) {
            g_snprintf(key, sizeof(key), "%s.label", rx);
            const char *name = dict_get(site, key, loc);
            g_snprintf(key, sizeof(key), "%s.version", rx);
            const char *version = dict_get(site, key, "");
            char *u = directory_json_fragment(url), *n = directory_json_fragment(name), *l = directory_json_fragment(loc), *v = directory_json_fragment(version);
            if (u && n && l && v) {
               g_string_append_printf(out,
                                      "%s{\"url\":\"%s\",\"name\":\"%s\",\"loc\":\"%s\","
                                      "\"driver\":\"openwebrx\",\"description\":\"Receiverbook: %s\"}",
                                      count ? "," : "", u, n, l, v);
               count++;
            }
            free(u);
            free(n);
            free(l);
            free(v);
         }
         if (uri) {
            g_uri_unref(uri);
         }
      }
      g_free(loc);
   }
   dict_free(site);
   g_string_append(out, "]}");
   if (count == 0 || out->len > RR_DIRECTORY_MAX_BODY) {
      g_string_free(out, TRUE);
      return NULL;
   }
   return g_string_free(out, FALSE);
}
