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
#include <string.h>
#include <stdlib.h>
#include <amxc/amxc_macros.h>
#include <amxc/amxc.h>
#include <amxp/amxp.h>

#include <amxd/amxd_object.h>
#include <amxd/amxd_action.h>
#include <amxb/amxb.h>
#include <debug/sahtrace.h>
#include <debug/sahtrace_macros.h>

#include "netlink.h"
#include "stats.h"
#include "thread.h"

#define ME "thread"

/**
 *  These sources are based on
 *  https://gitlab.com/prpl-foundation/components/core/modules/mod-dmstats/-/blob/dd0c3db64d78e3811c6fd65e49c09acfa3ec3377/src/stats-object_dm.c
 *
 *  The difference is that this implementation uses netlink to retrieve the stats, whereas NetDev is used in the linked module.
 *  We cannot use that module (NetDev) here because it's not accessible from within a container.
 */


#define TYPE_NETLINK 0
#define TYPE_MLE 1

static amxd_status_t read_mle_stats_cli(amxc_var_t* result);

/**
 * Overwrite the read function for the stats object
 */
static amxd_status_t stats_object_read(UNUSED amxd_object_t* object,
                                       UNUSED amxd_param_t* param,
                                       UNUSED amxd_action_t reason,
                                       const amxc_var_t* const args,
                                       amxc_var_t* const retval,
                                       UNUSED void* priv,
                                       int type) {
    amxd_status_t status = amxd_status_ok;
    amxc_string_t filter;
    amxc_var_t param_descr;
    amxc_var_t stats;
    amxp_expr_t* expr = NULL;
    amxp_expr_status_t expr_status = amxp_expr_status_ok;
    bool valid_output = false;
    amxc_var_init(&param_descr);
    amxc_string_init(&filter, 0);
    amxc_var_set_type(retval, AMXC_VAR_ID_HTABLE);
    status = amxd_action_object_read_filter(&filter, args);
    when_failed_trace(status, exit, ERROR, "Failed to read stats");
    amxc_var_init(&stats);
    amxc_var_set_type(&stats, AMXC_VAR_ID_HTABLE);

    if(type == TYPE_NETLINK) {
        retrieve_netlink_stats(&stats);
    } else if(type == TYPE_MLE) {
        read_mle_stats_cli(&stats);
    } else {
        SAH_TRACE_ERROR("invalid type");
        goto exit;
    }

    if(amxc_string_get(&filter, 0) != NULL) {
        when_failed_trace(amxp_expr_new(&expr, amxc_string_get(&filter, 0)), exit, ERROR, "Could not create expression");
    }
    amxc_htable_for_each(it, amxc_var_constcast(amxc_htable_t, &stats)) {
        const char* statname = amxc_htable_it_get_key(it);
        amxc_var_t* statvalue = amxc_var_from_htable_it(it);
        amxc_var_set_type(&param_descr, AMXC_VAR_ID_NULL);
        amxd_param_build_description(&param_descr,
                                     statname,
                                     amxc_var_type_of(statvalue),
                                     SET_BIT(amxd_pattr_read_only) |
                                     SET_BIT(amxd_pattr_variable),
                                     NULL);
        if((expr == NULL) || amxp_expr_eval_var(expr, &param_descr, &expr_status)) {
            amxc_var_set_key(retval, statname, statvalue, AMXC_VAR_FLAG_DEFAULT);
            valid_output = true;
        }
    }
    if(!valid_output) {
        status = amxd_status_parameter_not_found;
    }
exit:
    amxp_expr_delete(&expr);
    amxc_var_clean(&param_descr);
    amxc_var_clean(&stats);
    amxc_string_clean(&filter);
    return status;
}
amxd_status_t _stats_object_read_netlink(amxd_object_t* object,
                                         amxd_param_t* param,
                                         amxd_action_t reason,
                                         const amxc_var_t* const args,
                                         amxc_var_t* const retval,
                                         void* priv) {
    return stats_object_read(object, param, reason, args, retval, priv, TYPE_NETLINK);
}
amxd_status_t _stats_object_read_mle(amxd_object_t* object,
                                     amxd_param_t* param,
                                     amxd_action_t reason,
                                     const amxc_var_t* const args,
                                     amxc_var_t* const retval,
                                     void* priv) {
    return stats_object_read(object, param, reason, args, retval, priv, TYPE_MLE);
}

/**
 * Overwrite the list function for the stats object
 */
static amxd_status_t stats_object_list(amxd_object_t* object,
                                       amxd_param_t* param,
                                       amxd_action_t reason,
                                       const amxc_var_t* const args,
                                       amxc_var_t* const retval,
                                       void* priv,
                                       int type) {
    amxd_status_t status = amxd_status_ok;
    amxc_var_t* params = NULL;
    amxc_var_t stats;
    amxc_var_init(&stats);
    amxc_var_set_type(&stats, AMXC_VAR_ID_HTABLE);

    if(type == TYPE_NETLINK) {
        retrieve_netlink_stats(&stats);
    } else if(type == TYPE_MLE) {
        read_mle_stats_cli(&stats);
    } else {
        SAH_TRACE_ERROR("invalid type");
        goto exit;
    }

    status = amxd_action_object_list(object,
                                     param,
                                     reason,
                                     args,
                                     retval,
                                     priv);
    when_failed_trace(status, exit, ERROR, "Could not list stats");
    params = amxc_var_get_path(retval, "parameters", AMXC_VAR_FLAG_DEFAULT);
    amxc_htable_for_each(it, amxc_var_constcast(amxc_htable_t, &stats)) {
        const char* statname = amxc_htable_it_get_key(it);
        amxc_var_add(cstring_t, params, statname);
    }
exit:
    amxc_var_clean(&stats);
    return status;
}
amxd_status_t _stats_object_list_netlink(amxd_object_t* object,
                                         amxd_param_t* param,
                                         amxd_action_t reason,
                                         const amxc_var_t* const args,
                                         amxc_var_t* const retval,
                                         void* priv) {
    return stats_object_list(object, param, reason, args, retval, priv, TYPE_NETLINK);
}
amxd_status_t _stats_object_list_mle(amxd_object_t* object,
                                     amxd_param_t* param,
                                     amxd_action_t reason,
                                     const amxc_var_t* const args,
                                     amxc_var_t* const retval,
                                     void* priv) {
    return stats_object_list(object, param, reason, args, retval, priv, TYPE_MLE);
}

/**
 * Overwrite the describe function for the stats object
 */
static amxd_status_t stats_object_describe(amxd_object_t* object,
                                           amxd_param_t* param,
                                           amxd_action_t reason,
                                           const amxc_var_t* const args,
                                           amxc_var_t* const retval,
                                           void* priv,
                                           int type) {
    amxd_status_t status = amxd_status_ok;
    amxc_var_t stats;
    amxc_var_t* params = NULL;
    status = amxd_action_object_describe(object,
                                         param,
                                         reason,
                                         args,
                                         retval,
                                         priv);
    when_failed_trace(status, exit, ERROR, "Could not describe stats");

    params = amxc_var_get_path(retval, "parameters", AMXC_VAR_FLAG_DEFAULT);
    amxc_var_init(&stats);
    amxc_var_set_type(&stats, AMXC_VAR_ID_HTABLE);

    if(type == TYPE_NETLINK) {
        retrieve_netlink_stats(&stats);
    } else if(type == TYPE_MLE) {
        read_mle_stats_cli(&stats);
    } else {
        SAH_TRACE_ERROR("invalid type");
        goto exit;
    }

    amxc_htable_for_each(it, amxc_var_constcast(amxc_htable_t, &stats)) {
        const char* statname = amxc_htable_it_get_key(it);
        amxc_var_t* statvalue = amxc_var_from_htable_it(it);
        amxc_var_t* param_descr = amxc_var_add_key(amxc_htable_t,
                                                   params,
                                                   statname,
                                                   NULL);
        amxd_param_build_description(param_descr,
                                     statname,
                                     amxc_var_type_of(statvalue),
                                     SET_BIT(amxd_pattr_read_only) |
                                     SET_BIT(amxd_pattr_variable),
                                     NULL);
        amxc_var_set_key(param_descr, "Value", statvalue, AMXC_VAR_FLAG_UPDATE);
    }
exit:
    amxc_var_clean(&stats);
    return status;
}
amxd_status_t _stats_object_describe_netlink(amxd_object_t* object,
                                             amxd_param_t* param,
                                             amxd_action_t reason,
                                             const amxc_var_t* const args,
                                             amxc_var_t* const retval,
                                             void* priv) {
    return stats_object_describe(object, param, reason, args, retval, priv, TYPE_NETLINK);
}
amxd_status_t _stats_object_describe_mle(amxd_object_t* object,
                                         amxd_param_t* param,
                                         amxd_action_t reason,
                                         const amxc_var_t* const args,
                                         amxc_var_t* const retval,
                                         void* priv) {
    return stats_object_describe(object, param, reason, args, retval, priv, TYPE_MLE);
}

static amxd_status_t read_mle_stats_cli(amxc_var_t* result) {
    FILE* fp;
    char line[1024] = {0};
    amxd_status_t status = amxd_status_unknown_error;

    fp = popen(OT_CTL_COMMAND " counters mac", "r");
    when_null_trace(fp, exit, ERROR, "Could not get MLE counters");

    //amxc_var_t* entry = amxc_var_add(amxc_htable_t, result, NULL);
    while(fgets(line, sizeof(line), fp)) {
        int val = 0;
        char name[200] = {0};
        int ret = sscanf(line, "%[^:]: %d", name, &val);
        char* trimmedname = name + strspn(name, " \t");
        if(ret == 2) {
            amxc_var_add_key(int32_t, result, trimmedname, val);
        }
    }
    pclose(fp);

    status = amxd_status_ok;
exit:
    return status;
}
