// SPDX-License-Identifier: GPL-2.0-only
/* Compatibility exports only. The mixer, producer FIR, I/Q oscillator,
 * and streaming resampler implementation belongs to rrpb-engine.
 * No built-in DSP or SDK-less fallback. One generation is pinned by
 * librrpb-core so existing opaque handles and fanout remain compatible. */
#include <librustyrig/audio.engine.h>
#include <rrpb/engine.h>
#ifndef RR_PB_ENGINE_MODULE_DIR
#error "Configure the trusted patchbay module directory"
#endif

#define RRPB_FORWARD(ret, name, params, args) \
   ret name params { \
      const rrpb_engine_api_v1 *api = rrpb_engine_default(RR_PB_ENGINE_MODULE_DIR); \
      return api ? api->name args : (ret)0; \
   }
#define RRPB_FORWARD_VOID(ret, name, params, args) \
   ret name params { \
      const rrpb_engine_api_v1 *api = rrpb_engine_default(RR_PB_ENGINE_MODULE_DIR); \
      if (api) api->name args; \
   }
RRPB_ENGINE_FUNCTIONS(RRPB_FORWARD, RRPB_FORWARD_VOID)
#undef RRPB_FORWARD
#undef RRPB_FORWARD_VOID
