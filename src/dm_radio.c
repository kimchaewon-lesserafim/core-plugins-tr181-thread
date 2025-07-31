/****************************************************************************
**
** SPDX-License-Identifier: BSD-2-Clause-Patent
**
** SPDX-FileCopyrightText: Copyright (c) 2025 SoftAtHome
**
** Redistribution and use in source and binary forms, with or without modification,
** are permitted provided that the following conditions are met:
**
** 1. Redistributions of source code must retain the above copyright notice,
** this list of conditions and the following disclaimer.
**
** 2. Redistributions in binary form must reproduce the above copyright notice,
** this list of conditions and the following disclaimer in the documentation
** and/or other materials provided with the distribution.
**
** Subject to the terms and conditions of this license, each copyright holder
** and contributor hereby grants to those receiving rights under this license
** a perpetual, worldwide, non-exclusive, no-charge, royalty-free, irrevocable
** (except for failure to satisfy the conditions of this license) patent license
** to make, have made, use, offer to sell, sell, import, and otherwise transfer
** this software, where such license applies only to those patent claims, already
** acquired or hereafter acquired, licensable by such copyright holder or contributor
** that are necessarily infringed by:
**
** (a) their Contribution(s) (the licensed copyrights of copyright holders and
** non-copyrightable additions of contributors, in source or binary form) alone;
** or
**
** (b) combination of their Contribution(s) with the work of authorship to which
** such Contribution(s) was added by such copyright holder or contributor, if,
** at the time the Contribution is added, such addition causes such combination
** to be necessarily infringed. The patent license shall not apply to any other
** combinations which include the Contribution.
**
** Except as expressly stated above, no rights or licenses from any copyright
** holder or contributor is granted under this license, whether expressly, by
** implication, estoppel or otherwise.
**
** DISCLAIMER
**
** THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
** AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
** IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
** ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS OR CONTRIBUTORS BE
** LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
** DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
** SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
** CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
** OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE
** USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
**
****************************************************************************/

#include <sys/sysinfo.h>

#include <debug/sahtrace.h>
#include <debug/sahtrace_macros.h>

#include "thread.h"
#include "otbr.h"
#include "dm.h"
#include "dm_radio.h"

#define ME "thread"

#define LINE_BUFFER_SIZE 1024

#define MAC_SIZE 16             // hex string length is 16 bytes for a 64bit extended MAC address
#define MAC_STRLEN MAC_SIZE + 1 // add newline
#define ID_SIZE 4               // hex string length is 4 bytes for a 16bit short MAC address
#define ID_STRLEN ID_SIZE + 1   // add newline

#define STR_HELPER(x) #x
#define STR(x) STR_HELPER(x)

typedef struct _radio_info {
    time_t last_changed_timestamp;
} radio_info_t;

static uint64_t get_system_uptime(void) {
    uint64_t uptime = 0;
    struct sysinfo info;
    when_failed_trace(sysinfo(&info), exit, ERROR, "Could not read total uptime of the system");
    uptime = info.uptime;
exit:
    return uptime;
}

static void radio_init_priv(amxd_object_t* radio_obj) {
    radio_info_t* radio_info = (radio_info_t*) calloc(1, sizeof(radio_info_t));
    radio_obj->priv = radio_info;
    update_radio_timestamp(radio_obj);
}
void _radio_added(UNUSED const char* const sig_name,
                  const amxc_var_t* const data,
                  UNUSED void* const priv) {
    SAH_TRACE_INFO("Setting initial last change timestamp");
    amxd_object_t* radio_tmpl = amxd_dm_signal_get_object(thread_get_dm(), data);
    amxd_object_t* radio_obj = amxd_object_get_instance(radio_tmpl, NULL, GET_UINT32(data, "index"));
    radio_init_priv(radio_obj);
}

amxd_status_t _lastchange_read(amxd_object_t* radio_obj,
                               UNUSED amxd_param_t* param,
                               amxd_action_t reason,
                               UNUSED const amxc_var_t* const args,
                               amxc_var_t* const retval,
                               UNUSED void* priv) {
    amxd_status_t status = amxd_status_unknown_error;
    radio_info_t* radio_priv = NULL;
    time_t current_time = get_system_uptime();
    uint32_t lastchange = 0;

    if(reason != action_param_read) {
        SAH_TRACE_WARNING("Custom read handler for LastChange called with reason [%d]", reason);
        status = amxd_status_invalid_action;
        goto exit;
    }

    when_null_trace(radio_obj, exit, ERROR, "Radio object can not be NULL");

    radio_priv = (radio_info_t*) radio_obj->priv;

    if(radio_priv != NULL) {
        lastchange = current_time - radio_priv->last_changed_timestamp;
    }
    amxc_var_set(uint32_t, retval, lastchange);
    SAH_TRACE_INFO("Calculating last change value [%u]", lastchange);

    status = amxd_status_ok;

exit:
    return status;
}

void update_radio_timestamp(amxd_object_t* radio_obj) {
    radio_info_t* radio_priv = (radio_info_t*) radio_obj->priv;
    if(!radio_priv) {
        radio_init_priv(radio_obj);
        radio_priv = (radio_info_t*) radio_obj->priv;
    }
    radio_priv->last_changed_timestamp = get_system_uptime();
}

static amxd_status_t scan_cli(amxc_var_t* result) {
    FILE* fp;
    char line[LINE_BUFFER_SIZE] = {0};
    amxd_status_t status = amxd_status_unknown_error;

    fp = popen(OT_CTL_COMMAND " scan", "r");
    when_null_trace(fp, exit, ERROR, "Could not start scan");

    while(fgets(line, sizeof(line), fp)) {
        char id[ID_STRLEN];
        char mac[MAC_STRLEN];
        int channel = 0;
        int rssi = 0;
        int lqi = 0;

        int ret = sscanf(line, "| %" STR(ID_SIZE) "s | %" STR(MAC_SIZE) "s | %d | %d | %d |", id, mac, &channel, &rssi, &lqi);
        if(ret == 5) {
            amxc_var_t* entry = amxc_var_add(amxc_htable_t, result, NULL);
            amxc_var_add_key(cstring_t, entry, "PanID", id);
            amxc_var_add_key(cstring_t, entry, "MACAddress", mac);
            amxc_var_add_key(uint32_t, entry, "Channel", channel);
            amxc_var_add_key(int32_t, entry, "RSSI", rssi);
            amxc_var_add_key(uint32_t, entry, "LQI", lqi);
        }
    }
    pclose(fp);
    status = amxd_status_ok;
exit:
    return status;
}

static amxd_status_t energyscan_cli(amxc_var_t* result) {
    FILE* fp;
    char line[LINE_BUFFER_SIZE] = {0};
    amxd_status_t status = amxd_status_unknown_error;

    fp = popen(OT_CTL_COMMAND " scan energy", "r");
    when_null_trace(fp, exit, ERROR, "Could not start scan");

    while(fgets(line, sizeof(line), fp)) {
        int channel = 0;
        int rssi = 0;
        int ret = sscanf(line, "| %d | %d |", &channel, &rssi);
        if(ret == 2) {
            amxc_var_t* entry = amxc_var_add(amxc_htable_t, result, NULL);
            amxc_var_add_key(uint32_t, entry, "Channel", channel);
            amxc_var_add_key(int32_t, entry, "RSSI", rssi);
        }
    }
    pclose(fp);
    status = amxd_status_ok;
exit:
    return status;
}

amxd_status_t _Radio_Scan(UNUSED amxd_object_t* obj,
                          UNUSED amxd_function_t* func,
                          UNUSED amxc_var_t* args,
                          amxc_var_t* ret) {
    amxd_status_t status = amxd_status_unknown_error;

    amxc_var_set_type(ret, AMXC_VAR_ID_LIST);
    status = scan_cli(ret);

    return status;
}

amxd_status_t _Radio_EnergyScan(UNUSED amxd_object_t* obj,
                                UNUSED amxd_function_t* func,
                                UNUSED amxc_var_t* args,
                                amxc_var_t* ret) {
    amxd_status_t status = amxd_status_unknown_error;

    amxc_var_set_type(ret, AMXC_VAR_ID_LIST);
    status = energyscan_cli(ret);

    return status;
}

amxd_status_t change_radio_state(bool state) {
    const char** cmd = (const char*[]) {OT_CTL_COMMAND, "ifconfig", (state ? "up" : "down"), NULL};
    when_failed_trace(exec_command(cmd), error, WARNING, "Cannot set thread radio to [%s]", (state ? "up" : "down"));
    SAH_TRACE_INFO("Set radio state to [%s]", (state ? "enabled" : "disabled"));

    return amxd_status_ok;
error:
    return amxd_status_unknown_error;
}

void _Radio_set_state(UNUSED const char* const sig_name,
                      const amxc_var_t* const data,
                      UNUSED void* const priv) {
    amxc_var_t* params = GET_ARG(data, "parameters");
    amxc_var_t* enable = GET_ARG(params, "Enable");
    if(enable) {
        bool state = GET_BOOL(enable, "to");
        change_radio_state(state);
    }
}

void init_dm_radio(void) {
    amxd_object_t* obj = NULL;
    create_dm_instance("Thread.Radio", RADIO_NAME);
    obj = amxd_dm_findf(thread_get_dm(), "%s.", RADIO_PATH);
    radio_init_priv(obj);
}

