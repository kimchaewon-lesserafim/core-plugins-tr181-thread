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
#define SYNC_PROCESS_TIMEOUT_MS 4000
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

typedef struct {
    char* prefix;
    char* itf;
} firewall_route_t;

static firewall_route_t fw_route = {
    .prefix = NULL,
    .itf = NULL,
};

static amxp_timer_t* restart_otbr_timer = NULL;
static char* cached_lan_interface_name = NULL;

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

static void print_trace_char_array(const char* command[], int err, int result) {
    amxc_string_t str;
    amxc_string_init(&str, 0);

    for(int i = 0; command[i] != NULL; i++) {
        amxc_string_appendf(&str, "%s ", command[i]);
    }
    SAH_TRACE_INFO("exec: [%s] [%s] result: [%d] ", amxc_string_get(&str, 0), err == 0 ? "TX OK" : "TX FAIL", result);
    amxc_string_clean(&str);
}

int exec_command(const char* command[]) {
    int err = 0;
    int result = 0;
    amxp_subproc_t* subproc = NULL;

    amxp_subproc_new(&subproc);
    err = amxp_subproc_vstart_wait(subproc, SYNC_PROCESS_TIMEOUT_MS, (char**) command);
    result = amxp_subproc_get_exitstatus(subproc);
    amxp_subproc_delete(&subproc);

    print_trace_char_array(command, err, result);

    return result;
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

static char* get_bus_dm_param(const char* path, const char* param) {
    amxc_var_t getlist;
    amxc_var_init(&getlist);
    const char* retparam = NULL;
    char* ret = NULL;
    amxb_bus_ctx_t* bus = amxb_be_who_has(path);
    amxc_string_t pathparam;
    amxc_string_init(&pathparam, 0);
    amxc_string_setf(&pathparam, "%s%s", path, param);

    amxd_status_t s = amxb_get(bus, amxc_string_get(&pathparam, 0), 0, &getlist, 5);
    if(s != amxd_status_ok) {
        SAH_TRACE_ERROR("amxb_get error [%d]", s);
    }

    // "getlist" is a map in a map in a list,
    // so retrieve the first element of the list, then the first element of the first map,
    // and then the named parameter in the inner map.
    amxc_string_setf(&pathparam, "0.0.%s", param);
    retparam = GETP_CHAR(&getlist, amxc_string_get(&pathparam, 0));
    if(retparam) {
        ret = strdup(retparam);
    }

    amxc_var_clean(&getlist);
    amxc_string_clean(&pathparam);
    SAH_TRACE_INFO("Retrieving [%s] from [%s] bus [%p]", ret, path, bus);
    return ret;
}

static char* get_lan_interface(void) {
    amxd_object_t* threadobj = NULL;
    char* lan_itf_path = NULL;
    char* ll_path = NULL;
    char* lan_itf = NULL;

    if(cached_lan_interface_name) {
        // Even though this is a slight performance improvement,
        // caching the lan interface is a workaround for an obuspa + libamxb bug
        // where USP retrieval fails after a few USP GET requests
        return cached_lan_interface_name;
    }

    threadobj = amxd_dm_findf(thread_get_dm(), "%s", THREAD_DM);
    lan_itf_path = get_prefixed_value(cstring_t, threadobj, "LanInterface");

    ll_path = get_bus_dm_param(lan_itf_path, "LowerLayers");
    when_null_trace(ll_path, exit, ERROR, "lan interface not found");

    lan_itf = get_bus_dm_param(ll_path, "Name");
    when_null_trace(lan_itf, exit, ERROR, "lower layer not found");

    cached_lan_interface_name = lan_itf;

exit:
    free(ll_path);
    free(lan_itf_path);

    return lan_itf;
}

static void start_otbr_agent(bool force) {
    char* lan_itf = NULL;
    char* tty_dev = NULL;
    amxd_object_t* threadobj = amxd_dm_findf(thread_get_dm(), "%s", THREAD_DM);
    amxd_object_t* brobj = amxd_dm_findf(thread_get_dm(), "%s", BR_PATH);
    bool enable = amxd_object_get_value(bool, brobj, "Enable", NULL);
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

        lan_itf = get_lan_interface();
        if(!lan_itf || !*lan_itf) {
            SAH_TRACE_ERROR("Empty lan interface");
            // this could be due to a temporary USP read error, so retry later
            start_restart_otbr_timer();
            goto error;
        }
        tty_dev = get_prefixed_value(cstring_t, threadobj, "TTYDevice");
        if(!tty_dev) {
            SAH_TRACE_ERROR("Empty tty device");
            goto error;
        }
        bool usecpc = get_prefixed_value(bool, threadobj, "UseCPC");

        amxc_string_appendf(&otbrcmd, "/usr/sbin/otbr-agent -v -I %s -B %s \"spinel+%s%s",
                            RADIO_NAME,
                            lan_itf,
                            (usecpc ? "cpc://cpcd_0?iid=2&iid-list=0" : "hdlc+uart://"),
                            (usecpc ? "" : tty_dev));
        if(get_prefixed_value(bool, threadobj, "EnableHardwareFlowControl")) {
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
    free(tty_dev);
    amxc_string_clean(&otbrcmd);
}


static void stop_otbr_agent(void) {
    if(otbr.proc) {
        if(amxp_subproc_is_running(otbr.proc)) {
            // subproc_kill won't kill child of 'sh', so need to kill manually
            if(exec_command((const char* []) {"killall", "otbr-agent", NULL})) {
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
    amxc_string_appendf(&cmd, OT_CTL_COMMAND " br %s favored", type);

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

static void clean_fw_route(void) {
    const char** ipcmd = NULL;

    if((fw_route.prefix == NULL) && (fw_route.itf == NULL)) {
        return;
    }

    ipcmd = (const char*[]) {"ip", "r", "del", fw_route.prefix, "dev", fw_route.itf, NULL};
    when_failed_trace(exec_command(ipcmd), exit, WARNING, "Cannot delete ip route");

    ipcmd = (const char*[]) {"ip6tables", "-t", "raw", "-D", "PREROUTING6_Spoofing", "-s", fw_route.prefix, "-j", "ACCEPT", NULL};
    when_failed_trace(exec_command(ipcmd), exit, WARNING, "Cannot delete ip6tables rule");

exit:
    free(fw_route.prefix);
    fw_route.prefix = NULL;
    free(fw_route.itf);
    fw_route.itf = NULL;
}

void _setup_firewall(UNUSED const char* const sig_name,
                     UNUSED const amxc_var_t* const data,
                     UNUSED void* const priv) {
    const char** ipcmd = NULL;
    char* onlink_ipv6_prefix = otbr_getOnLinkIpv6Prefix();
    amxd_object_t* threadobj = amxd_dm_findf(thread_get_dm(), "%s", THREAD_DM);
    char* lan_itf = get_lan_interface();

    SAH_TRACE_INFO("Setting up ipv6 routes and rules");

    when_null_trace(onlink_ipv6_prefix, exit, ERROR, "Cannot get ipv6 on link prefix");
    when_null_trace(lan_itf, exit, ERROR, "Cannot get lan interface");
    when_null_trace(threadobj, exit, ERROR, "Cannot get Thread DM object");

    handle_routingref();

    //clean the previous firewall route first, if it exists
    clean_fw_route();

    ipcmd = (const char*[]) {"ip", "r", "add", onlink_ipv6_prefix, "dev", lan_itf, NULL};
    when_failed_trace(exec_command(ipcmd), exit, WARNING, "Cannot add ip route");
    fw_route.prefix = strdup(onlink_ipv6_prefix);
    fw_route.itf = strdup(lan_itf);

    ipcmd = (const char*[]) {"ip6tables", "-t", "raw", "-I", "PREROUTING6_Spoofing", "2", "-s", onlink_ipv6_prefix, "-j", "ACCEPT", NULL};
    when_failed_trace(exec_command(ipcmd), exit, WARNING, "Cannot add PREROUTING ip6table");

    ipcmd = (const char*[]) {"ip6tables", "-C", "FORWARD6_First", "-i", RADIO_NAME, "-j", "ACCEPT", NULL};
    if(exec_command(ipcmd)) {
        ipcmd = (const char*[]) {"ip6tables", "-I", "FORWARD6_First", "-i", RADIO_NAME, "-j", "ACCEPT", NULL};
        when_failed_trace(exec_command(ipcmd), exit, WARNING, "Cannot set input ip6table");
    }
    ipcmd = (const char*[]) {"ip6tables", "-C", "FORWARD6_First", "-o", RADIO_NAME, "-j", "ACCEPT", NULL};
    if(exec_command(ipcmd)) {
        ipcmd = (const char*[]) {"ip6tables", "-I", "FORWARD6_First", "-o", RADIO_NAME, "-j", "ACCEPT", NULL};
        when_failed_trace(exec_command(ipcmd), exit, WARNING, "Cannot set output ip6table");
    }

exit:
    free(onlink_ipv6_prefix);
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
    if(get_prefixed_value(bool, amxd_dm_findf(thread_get_dm(), THREAD_DM), "ManageOTBR")) {
        start_otbr_agent(false);
        amxp_timer_new(&restart_otbr_timer, restart_otbr_timer_callback, NULL);
    }
}

void clean_otbr(void) {
    if(get_prefixed_value(bool, amxd_dm_findf(thread_get_dm(), THREAD_DM), "ManageOTBR")) {
        amxp_timer_delete(&restart_otbr_timer);
        stop_otbr_agent();
    }

    clean_fw_route();

    free(cached_lan_interface_name);
    cached_lan_interface_name = NULL;
}
