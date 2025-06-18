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
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <strings.h>

#include <debug/sahtrace.h>
#include <debug/sahtrace_macros.h>

#include "thread.h"
#include "dm.h"
#include "otbr.h"
#include "curl.h"
#include "topology.h"
#include "inotify.h"
#include "netlink.h"
#include "rest.h"
#include "mngr.h"

#define ME "mngr"

static amxp_timer_t* polling_timer = NULL;

static void polling_timer_callback(UNUSED amxp_timer_t* timer, UNUSED void* priv) {
    amxd_object_t* obj = amxd_dm_findf(thread_get_dm(), "Thread");
    uint32_t itv = get_prefixed_value(uint32_t, obj, "PollingInterval");
    amxd_object_t* node = amxd_object_findf(obj, "Node.br1");
    bool connected = amxd_object_get_value(bool, node, "Connected", NULL);
    if(connected) {
        send_topology_request();
    }
    if(itv != 0) {
        amxp_timer_start(polling_timer, itv * 1000);
    }
}

void start_polling_timer(void) {
    amxp_timer_new(&polling_timer, polling_timer_callback, NULL);
    amxp_timer_start(polling_timer, 1000);
    SAH_TRACE_INFO("Start polling timer");
}

// write action handler
amxd_status_t _polling_set_interval(amxd_object_t* object,
                                    amxd_param_t* param,
                                    amxd_action_t reason,
                                    const amxc_var_t* const args,
                                    amxc_var_t* const retval,
                                    void* priv) {
    amxd_status_t status = amxd_action_param_write(object, param, reason, args, retval, priv);
    SAH_TRACE_INFO("Enter action handler [%d]", status);

    if(status == amxd_status_ok) {
        uint32_t itv = amxc_var_constcast(uint32_t, &param->value);
        if(itv == 0) {
            SAH_TRACE_INFO("Stop polling timer");
            amxp_timer_stop(polling_timer);
        } else {
            SAH_TRACE_INFO("Set polling timer interval [%d]", itv);
            amxp_timer_start(polling_timer, 0);
        }
    }

    return status;
}

static void handle_first_start(amxp_timer_t* timer, UNUSED void* priv) {
    char* panid = getenv("THREAD_PANID");
    char* ext_panid = getenv("THREAD_EXT_PANID");
    char* network_name = getenv("THREAD_NETWORK_NAME");
    char* network_key = getenv("THREAD_NETWORK_KEY");
    const char** initcmd = NULL;
    const char prefix[] = "0x";
    amxc_string_t panid_prefixed;
    amxc_string_init(&panid_prefixed, 0);

    set_prefixed_bool_param(THREAD_DM, "FirstStart", false);
    when_str_empty_trace(panid, exit, WARNING, "No panid found in environment variable");
    when_str_empty_trace(ext_panid, exit, WARNING, "No ext_panid found in environment variable");
    when_str_empty_trace(network_name, exit, WARNING, "No network_name found in environment variable");
    when_str_empty_trace(network_key, exit, WARNING, "No network_key found in environment variable");

    SAH_TRACE_INFO("First start: initialize new thread data set");
    initcmd = (const char*[]) {"/usr/sbin/ot-ctl", "dataset", "init", "new", NULL};
    when_failed_trace(exec_command(initcmd), exit, ERROR, "Could not init random dataset");

    SAH_TRACE_INFO("First start: loading initial thread data set");
    amxc_string_appendf(&panid_prefixed, "%s%s", prefix, panid);
    initcmd = (const char*[]) {"/usr/sbin/ot-ctl", "dataset", "panid", amxc_string_get(&panid_prefixed, 0), NULL};
    when_failed_trace(exec_command(initcmd), exit, ERROR, "Could not init panid");

    initcmd = (const char*[]) {"/usr/sbin/ot-ctl", "dataset", "extpanid", ext_panid, NULL};
    when_failed_trace(exec_command(initcmd), exit, ERROR, "Could not init extpanid");

    initcmd = (const char*[]) {"/usr/sbin/ot-ctl", "dataset", "networkname", network_name, NULL};
    when_failed_trace(exec_command(initcmd), exit, ERROR, "Could not init networkname");

    initcmd = (const char*[]) {"/usr/sbin/ot-ctl", "dataset", "networkkey", network_key, NULL};
    when_failed_trace(exec_command(initcmd), exit, ERROR, "Could not init networkkey");

    initcmd = (const char*[]) {"/usr/sbin/ot-ctl", "dataset", "commit", "pending", NULL};
    when_failed_trace(exec_command(initcmd), exit, ERROR, "Could not commit pending dataset");

exit:
    amxc_string_clean(&panid_prefixed);
    amxp_timer_delete(&timer);
    return;
}

void init_thread_service(void) {
    start_polling_timer();
    if(init_webservice_connection() < 0) {
        SAH_TRACE_ERROR("Cannot init webservice connection");
    }
    if(init_inotify() < 0) {
        SAH_TRACE_ERROR("Cannot init inotify watch");
    }
    init_rest();
    init_otbr();
    if(init_netlink_connection() < 0) {
        SAH_TRACE_ERROR("Cannot init netlink connection");
    }
    // if first start, read env var dataset if it exists
    if(get_prefixed_value(bool, amxd_dm_findf(thread_get_dm(), THREAD_DM), "FirstStart")) {
        // delay 3s to get otbr to init before sending it a request.
        amxp_timer_t* fs_timer = NULL;
        amxp_timer_new(&fs_timer, handle_first_start, NULL);
        amxp_timer_start(fs_timer, 3000);
    }
}

void clean_thread_service(void) {
    amxp_timer_delete(&polling_timer);
    clean_otbr();
    cleanup_netlink_connection();
    clean_inotify();
}

