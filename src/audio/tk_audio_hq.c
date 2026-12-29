/* Connects the engine's high quality sound renderer (psxrecomp spu_hq.h) with
 * the title's volumes, pause fade and gore sounds. */
#include "tk_audio_plugin.h"

#include "mod_plugins.h"
#include "spu_hq.h"

PSX_MOD_CONSTRUCTOR(tk_audio_hq_connect) {
    spu_hq_set_mix(tk_audio_plugin_mix_buses);
    tk_audio_plugin_set_enhanced_hook(spu_hq_set_enabled);
}
