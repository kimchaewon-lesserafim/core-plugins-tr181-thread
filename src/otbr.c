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
#include <string.h>
#include <sys/socket.h>
#include <errno.h>

#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>

//mutex :
#include <pthread.h>
#include <errno.h>

#include <debug/sahtrace.h>
#include <debug/sahtrace_macros.h>

#include "thread.h"

#include <amxb/amxb.h>

#include "dm.h"
#include "otbr.h"

#define TERMINATE_TIMEOUT_MS 100
#define PROCESS_STILL_RUNNING 1
#define RESTART_INTERVAL 3

#define ME "thread"

typedef struct {
    amxp_subproc_t* proc;
    bool running;
} otbr_proc_t;

static otbr_proc_t otbr = {
    .proc = NULL,
    .running = false,
};

static amxp_timer_t* restart_otbr_timer = NULL;

static void stop_restart_otbr_timer(void) {
    amxp_timer_stop(restart_otbr_timer);
    SAH_TRACE_INFO("Stop restart otbr timer ");
}

static void start_restart_otbr_timer(void) {
    amxp_timer_start(restart_otbr_timer, RESTART_INTERVAL * 1000);
    SAH_TRACE_INFO("Start restart otbr timer ");
}

static void set_otbr_status(const char* status) {
    set_dm_param(BR_PATH, "Status", status);
    if(!strcmp(status, "Stopped")) {
        // since sync with otbr is not possible when otbr is killed, setting device role manually
        set_dm_param_bool(NODE_PATH, "Connected", false);
    }
}

static void slot_proc_stop(const char* const sig_name,
                           const amxc_var_t* const data,
                           UNUSED void* priv) {
    int pid = amxc_var_dyncast(int64_t, amxc_var_get_key(data, "PID", AMXC_VAR_FLAG_DEFAULT));
    SAH_TRACE_INFO("Stop signal received for otbr process [%s] pid [%d]", sig_name, pid);

    if(otbr.running) {
        set_otbr_status("Error");
    }

    start_restart_otbr_timer();
}

static char* get_prefixed_cstring_param(amxd_object_t* object, const char* param) {
    char* value = NULL;
    amxd_status_t status;
    const char* prefix = get_vendor_prefix();

    amxc_string_t prefix_param;
    amxc_string_init(&prefix_param, 0);

    if(amxc_string_setf(&prefix_param, "%s%s", prefix, param) != 0) {
        SAH_TRACEZ_ERROR(ME, "Failed to construct prefixed param: %s%s", prefix, param);
        goto exit;
    }

    value = amxd_object_get_value(cstring_t, object, amxc_string_get(&prefix_param, 0), &status);
    if(status != amxd_status_ok) {
        SAH_TRACEZ_ERROR(ME, "Failed to read prefixed param: %s%s", prefix, param);
    }

exit:
    amxc_string_clean(&prefix_param);
    return value;
}

static bool get_prefixed_bool_param(amxd_object_t* object, const char* param) {
    bool value = false;
    amxd_status_t status;
    const char* prefix = get_vendor_prefix();

    amxc_string_t prefix_param;
    amxc_string_init(&prefix_param, 0);

    if(amxc_string_setf(&prefix_param, "%s%s", prefix, param) != 0) {
        SAH_TRACEZ_ERROR(ME, "Failed to construct prefixed param: %s%s", prefix, param);
        goto exit;
    }

    value = amxd_object_get_value(bool, object, amxc_string_get(&prefix_param, 0), &status);
    if(status != amxd_status_ok) {
        SAH_TRACEZ_ERROR(ME, "Failed to read prefixed param: %s%s", prefix, param);
    }

exit:
    amxc_string_clean(&prefix_param);
    return value;
}

static void start_otbr_agent(bool force) {
    char* lan_itf = NULL;
    char* tty_dev = NULL;
    amxd_object_t* threadobj = amxd_dm_findf(thread_get_dm(), "%s", THREAD_DM);
    amxd_object_t* radioobj = amxd_dm_findf(thread_get_dm(), "%s", RADIO_PATH);
    bool enable = amxd_object_get_value(bool, radioobj, "Enable", NULL);
    amxc_string_t otbrcmd;
    amxc_string_init(&otbrcmd, 0);

    when_true_trace(otbr.running, error, WARNING, "otbr-agent already running");

    if(enable || force) {
        int devNull = open("/dev/null", O_WRONLY);

        amxp_subproc_new(&otbr.proc);
        if(devNull > -1) {
            otbr.proc->fd[1][0] = devNull;
            otbr.proc->fd[2][0] = devNull;
        }
        amxp_slot_connect(amxp_subproc_get_sigmngr(otbr.proc), "stop", NULL, slot_proc_stop, NULL);

        lan_itf = get_prefixed_cstring_param(threadobj, "LanInterface");
        if(!lan_itf || !*lan_itf) {
            SAH_TRACE_ERROR("Empty lan interface");
            goto error;
        }
        tty_dev = get_prefixed_cstring_param(threadobj, "TTYDevice");
        if(!tty_dev) {
            SAH_TRACE_ERROR("Empty tty device");
            goto error;
        }
        bool usecpc = get_prefixed_bool_param(threadobj, "UseCPC");

        amxc_string_appendf(&otbrcmd, "/usr/sbin/otbr-agent -v -I %s -B %s \"spinel+%s%s",
                            RADIO_NAME,
                            lan_itf,
                            (usecpc ? "cpc://cpcd_0?iid=2&iid-list=0" : "hdlc+uart://"),
                            (usecpc ? "" : tty_dev));
        if(get_prefixed_bool_param(threadobj, "EnableHardwareFlowControl")) {
            amxc_string_appendf(&otbrcmd, "?uart-flow-control");
        }
        amxc_string_appendf(&otbrcmd, "\" trel://%s", lan_itf);
        const char* arguments[] = {"sh", "-c", amxc_string_get(&otbrcmd, 0), NULL};

        amxp_subproc_vstart(otbr.proc, (char**) arguments);

        SAH_TRACE_INFO("Launching otbr-agent [%s]", arguments[2]);

        set_otbr_status("Running");
        otbr.running = true;
        goto exit;
    } else {
        SAH_TRACE_NOTICE("Won't launch otbr-agent, service not enabled");
        goto error;
    }

error:
    set_otbr_status("Error");
    amxp_subproc_delete(&otbr.proc);
exit:
    free(lan_itf);
    free(tty_dev);
    amxc_string_clean(&otbrcmd);
}


static void stop_otbr_agent(void) {
    if(otbr.proc) {
        if(amxp_subproc_is_running(otbr.proc)) {
            // subproc_kill won't kill child of 'sh', so need to kill manually
            if(system("killall otbr-agent")) {
                SAH_TRACE_INFO("Error killing");
            }
            amxp_subproc_kill(otbr.proc, SIGTERM);
            SAH_TRACE_INFO("Terminating otbr-agent process");
            if(amxp_subproc_wait(otbr.proc, TERMINATE_TIMEOUT_MS) == PROCESS_STILL_RUNNING) {
                SAH_TRACE_WARNING("Force killing after %dms", TERMINATE_TIMEOUT_MS);
                amxp_subproc_kill(otbr.proc, SIGKILL);
            }
        }
        otbr.running = false;
        set_otbr_status("Stopped");
        amxp_subproc_delete(&otbr.proc);
    }
}

static void restart_otbr_timer_callback(UNUSED amxp_timer_t* timer, UNUSED void* priv) {
    SAH_TRACE_INFO("Trying to restart otbr-agent ");
    stop_restart_otbr_timer();
    stop_otbr_agent();
    start_otbr_agent(true);
}

static char* otbr_getPrefix(const char* type) {
    FILE* fp;
    char line[1024] = {0};
    char* prefix = NULL;
    amxc_string_t cmd;

    amxc_string_init(&cmd, 0);
    amxc_string_appendf(&cmd, "ot-ctl br %s favored", type);

    fp = popen(amxc_string_get(&cmd, 0), "r");
    when_null_trace(fp, exit, ERROR, "Cannot run ot-ctl");

    if(fgets(line, sizeof(line), fp)) {
        prefix = strdup(line);
        int len = strlen(prefix);
        prefix[len - 2] = '\0'; //remove newline \n\r
        char* space_pos = strchr(prefix, ' ');
        if(space_pos) {
            // remove suffixes from ipv6 prefix
            // eg  "fd75:d78f:9a3b:1::/64 prf:low" => "fd75:d78f:9a3b:1::/64"
            *space_pos = '\0';
        }
    }

    SAH_TRACE_INFO("Retrieve onlink prefix [%s]", prefix);
    pclose(fp);
exit:
    amxc_string_clean(&cmd);
    return prefix;
}

char* otbr_getOnLinkIpv6Prefix(void) {
    return otbr_getPrefix("onlinkprefix");
}

char* otbr_getOffMeshRoutableIpv6Prefix(void) {
    return otbr_getPrefix("omrprefix");
}

static void handle_routingref(void) {
    const char* routingpath = NULL;
    char* onlink_ipv6_prefix = otbr_getOnLinkIpv6Prefix();
    amxc_var_t routerlist;
    amxc_var_init(&routerlist);

    when_null_trace(onlink_ipv6_prefix, exit, WARNING, "Cannot retrieve on-link prefix");

    amxb_bus_ctx_t* bus = amxb_be_who_has_ex(ROUTINGROUTER_PATH, true);
    amxb_get(bus, ROUTINGROUTER_PATH, 0, &routerlist, 5);
    SAH_TRACE_INFO("Retrieving [%s] from bus:[%p]", ROUTINGROUTER_PATH, bus);
    amxc_llist_for_each(it, amxc_var_constcast(amxc_llist_t, &routerlist)) {
        const amxc_var_t* routerobj = amxc_var_from_llist_it(it);
        amxc_htable_for_each(it2, amxc_var_constcast(amxc_htable_t, routerobj)) {
            const char* routerpath = amxc_htable_it_get_key(it2);
            amxc_string_t ip6path;
            amxc_var_t ipv6forw_list;

            amxc_string_init(&ip6path, 0);
            amxc_var_init(&ipv6forw_list);

            amxc_string_appendf(&ip6path, "%s%s", routerpath, "IPv6Forwarding.");
            SAH_TRACE_INFO("Retrieving [%s]", amxc_string_get(&ip6path, 0));
            amxb_get(bus, amxc_string_get(&ip6path, 0), 0, &ipv6forw_list, 5);
            amxc_llist_for_each(it3, amxc_var_constcast(amxc_llist_t, &ipv6forw_list)) {
                const amxc_var_t* ip6fobj = amxc_var_from_llist_it(it3);
                amxc_htable_for_each(it4, amxc_var_constcast(amxc_htable_t, ip6fobj)) {
                    amxc_var_t* ip6fvar = amxc_var_from_htable_it(it4);
                    const char* routerprefix = GET_CHAR(ip6fvar, "DestIPPrefix");
                    if(routerprefix && !strcmp(routerprefix, onlink_ipv6_prefix)) {
                        SAH_TRACE_INFO("Prefix match found");
                        routingpath = routerpath;
                    }
                }
            }
            amxc_string_clean(&ip6path);
            amxc_var_clean(&ipv6forw_list);
        }
    }

    if(routingpath != NULL) {
        set_dm_param(BR_PATH, "RoutingRef", routingpath);
    }

exit:
    free(onlink_ipv6_prefix);
    amxc_var_clean(&routerlist);
}

void _setup_firewall(UNUSED const char* const sig_name,
                     UNUSED const amxc_var_t* const data,
                     UNUSED void* const priv) {
    amxc_string_t ipcmd1;
    amxc_string_t ipcmd2;
    char* onlink_ipv6_prefix = otbr_getOnLinkIpv6Prefix();
    amxd_object_t* threadobj = amxd_dm_findf(thread_get_dm(), "%s", THREAD_DM);
    char* lan_itf = get_prefixed_cstring_param(threadobj, "LanInterface");

    SAH_TRACE_INFO("Setting up ipv6 routes and rules");

    when_null_trace(onlink_ipv6_prefix, exit, ERROR, "Cannot get ipv6 on link prefix");
    when_null_trace(lan_itf, exit, ERROR, "Cannot get lan interface");
    when_null_trace(threadobj, exit, ERROR, "Cannot get Thread DM object");

    amxc_string_init(&ipcmd1, 0);
    amxc_string_init(&ipcmd2, 0);
    amxc_string_appendf(&ipcmd1, "ip r add %s dev %s", onlink_ipv6_prefix, lan_itf);
    amxc_string_appendf(&ipcmd2, "ip6tables -t raw -I PREROUTING6_Spoofing 2 -s %s -j ACCEPT", onlink_ipv6_prefix);

    handle_routingref();

    SAH_TRACE_INFO("run: %s", amxc_string_get(&ipcmd1, 0));
    SAH_TRACE_INFO("run: %s", amxc_string_get(&ipcmd2, 0));
    when_failed_trace(system(amxc_string_get(&ipcmd1, 0)), exit, WARNING, "Cannot add ip route");
    when_failed_trace(system(amxc_string_get(&ipcmd2, 0)), exit, WARNING, "Cannot PREROUTING ip6table");
    when_failed_trace(system("ip6tables -I FORWARD6_First -i " RADIO_NAME " -j ACCEPT"), exit, WARNING, "Cannot set input ip6table");
    when_failed_trace(system("ip6tables -I FORWARD6_First -o " RADIO_NAME " -j ACCEPT"), exit, WARNING, "Cannot set output ip6table");

exit:
    free(onlink_ipv6_prefix);
    free(lan_itf);
    amxc_string_clean(&ipcmd1);
    amxc_string_clean(&ipcmd2);
}

void otbr_enable(void) {
    SAH_TRACE_INFO("Enabling thread");
    start_otbr_agent(true);
}

void otbr_disable(void) {
    SAH_TRACE_INFO("Disabling thread");
    stop_otbr_agent();
}

void init_otbr(void) {
    if(get_prefixed_bool_param(amxd_dm_findf(thread_get_dm(), THREAD_DM), "ManageOTBR")) {
        start_otbr_agent(false);
        amxp_timer_new(&restart_otbr_timer, restart_otbr_timer_callback, NULL);
    }
}

void clean_otbr(void) {
    if(get_prefixed_bool_param(amxd_dm_findf(thread_get_dm(), THREAD_DM), "ManageOTBR")) {
        amxp_timer_delete(&restart_otbr_timer);
        stop_otbr_agent();
    }
}
