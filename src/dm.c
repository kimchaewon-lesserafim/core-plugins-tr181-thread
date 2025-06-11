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

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <debug/sahtrace.h>
#include <debug/sahtrace_macros.h>

#include "thread.h"
#include "dm.h"
#include "otbr.h"
#include "rest.h"
#include "topology.h"
#include "stats.h"

#define ME "thread"

amxd_status_t create_dm_instance(const char* path, const char* key) {
    amxd_status_t s = amxd_status_ok;
    amxd_object_t* templ = amxd_dm_findf(thread_get_dm(), "%s", path);
    amxd_object_t* inst = amxd_object_findf(templ, "%s", key);
    if(!inst) {
        amxd_trans_t trans;
        amxd_trans_init(&trans);
        amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
        amxd_trans_select_object(&trans, templ);
        amxd_trans_add_inst(&trans, 0, key);
        amxd_trans_set_value(cstring_t, &trans, "Alias", key);
        s = amxd_trans_apply(&trans, thread_get_dm());
        amxd_trans_clean(&trans);
        if(s != amxd_status_ok) {
            SAH_TRACE_ERROR("Could not create instance [%s] on [%s] err:[%d]", path, key, s);
        }
    }
    return s;
}

amxd_status_t set_dm_param(const char* path, const char* name, const char* value) {
    amxd_status_t s = amxd_status_ok;
    amxd_object_t* obj = amxd_dm_findf(thread_get_dm(), "%s", path);
    amxd_trans_t trans;
    amxd_trans_init(&trans);
    amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
    amxd_trans_select_object(&trans, obj);
    amxd_trans_set_value(cstring_t, &trans, name, value);
    s = amxd_trans_apply(&trans, thread_get_dm());
    amxd_trans_clean(&trans);
    if(s != amxd_status_ok) {
        SAH_TRACE_ERROR("Transaction failed [%s] [%s] [%s] [%d]", path, name, value, s);
    }
    return s;
}

amxd_status_t set_dm_param_bool(const char* path, const char* name, bool value) {
    amxd_status_t s = amxd_status_ok;
    amxd_object_t* obj = amxd_dm_findf(thread_get_dm(), "%s", path);
    amxd_trans_t trans;
    amxd_trans_init(&trans);
    amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
    amxd_trans_select_object(&trans, obj);
    amxd_trans_set_value(bool, &trans, name, value);
    s = amxd_trans_apply(&trans, thread_get_dm());
    amxd_trans_clean(&trans);
    if(s != amxd_status_ok) {
        SAH_TRACE_ERROR("Transaction failed [%s] [%s] [%s] [%d]", path, name, value ? "true" : "false", s);
    }
    return s;
}

#define DEFINE_GET_PREFIXED_FUNC(type) \
    type get_prefixed_ ## type(amxd_object_t * object, const char* param) { \
        type value = (type) 0; \
        amxd_status_t status; \
        const char* prefix = get_vendor_prefix(); \
\
        amxc_string_t prefix_param; \
        amxc_string_init(&prefix_param, 0); \
        when_failed_trace(amxc_string_setf(&prefix_param, "%s%s", prefix, param), exit, ERROR, "Failed to construct prefixed param: %s%s", prefix, param); \
\
        value = amxd_object_get_ ## type(object, amxc_string_get(&prefix_param, 0), &status); \
        if(status != amxd_status_ok) { \
            SAH_TRACEZ_ERROR(ME, "Failed to read prefixed param: %s%s", prefix, param); \
        } \
\
exit: \
        amxc_string_clean(&prefix_param); \
        return value; \
    } \


// Generate helpers functions for reading types: cstring_t, bool, uint32_t
DEFINE_GET_PREFIXED_FUNC(cstring_t)
DEFINE_GET_PREFIXED_FUNC(bool)
DEFINE_GET_PREFIXED_FUNC(uint32_t)


void set_prefixed_bool_param(const char* path, const char* param, bool value) {
    const char* prefix = get_vendor_prefix();
    amxc_string_t prefix_param;
    amxc_string_init(&prefix_param, 0);
    when_failed_trace(amxc_string_setf(&prefix_param, "%s%s", prefix, param), exit, ERROR, "Failed to construct prefixed param: %s%s", prefix, param);
    set_dm_param_bool(path, amxc_string_get(&prefix_param, 0), value);

exit:
    amxc_string_clean(&prefix_param);
}

void _BorderRouter_set_otbr_state(UNUSED const char* const sig_name,
                                  const amxc_var_t* const data,
                                  UNUSED void* const priv) {
    amxc_var_t* params = GET_ARG(data, "parameters");
    amxc_var_t* enable = GET_ARG(params, "Enable");
    if(enable) {
        bool state = GET_BOOL(enable, "to");
        SAH_TRACE_INFO("OTBR set state [%s]", (state ? "enable" : "disable"));
        if(state) {
            otbr_enable();
        } else {
            otbr_disable();
        }
    }
}

void _MLE_set_state(UNUSED const char* const sig_name,
                    const amxc_var_t* const data,
                    UNUSED void* const priv) {
    amxc_var_t* params = GET_ARG(data, "parameters");
    amxc_var_t* enable = GET_ARG(params, "Enable");
    if(enable) {
        bool state = GET_BOOL(enable, "to");
        SAH_TRACE_INFO("Thread set state [%s]", (state ? "enable" : "disable"));
        send_thread_set_state_request(state);
    }
}

amxd_status_t _MLE_getActiveDataset(UNUSED amxd_object_t* obj,
                                    amxd_function_t* func,
                                    UNUSED amxc_var_t* args,
                                    amxc_var_t* ret) {
    deferred_userdata_t* du = NULL;
    amxd_status_t status = amxd_status_unknown_error;
    uint64_t id = 0;
    amxc_var_set_type(ret, AMXC_VAR_ID_CSTRING);

    amxd_status_t sd = amxd_function_defer(func, &id, ret, NULL, NULL);
    when_failed_trace(sd, error, ERROR, "failed to defer");

    du = calloc(1, sizeof(deferred_userdata_t));
    when_null_trace(du, error, ERROR, "Alloc error");
    du->deferred = true;
    du->deferid = id;

    when_failed_trace(send_dataset_tlvs_request(du, true), error, ERROR, "Cannot send request");
    status = amxd_status_deferred;
    return status;
error:
    free(du);
    return status;
}

amxd_status_t _MLE_setActiveDataset(UNUSED amxd_object_t* obj,
                                    UNUSED amxd_function_t* func,
                                    amxc_var_t* args,
                                    amxc_var_t* ret) {
    deferred_userdata_t* du = NULL;
    amxd_status_t status = amxd_status_unknown_error;
    uint64_t id = 0;
    const char* tlvs = GET_CHAR(args, "tlvs");

    amxd_status_t sd = amxd_function_defer(func, &id, ret, NULL, NULL);
    when_failed_trace(sd, error, ERROR, "failed to defer");

    du = calloc(1, sizeof(deferred_userdata_t));
    when_null_trace(du, error, ERROR, "Alloc error");
    du->deferred = true;
    du->deferid = id;

    when_failed_trace(send_dataset_put_request(tlvs, true, du), error, ERROR, "Cannot send request");
    status = amxd_status_deferred;
    return status;
error:
    free(du);
    return status;
}

amxd_status_t _MLE_getPendingDataset(UNUSED amxd_object_t* obj,
                                     amxd_function_t* func,
                                     UNUSED amxc_var_t* args,
                                     amxc_var_t* ret) {
    deferred_userdata_t* du = NULL;
    amxd_status_t status = amxd_status_unknown_error;
    uint64_t id = 0;
    amxc_var_set_type(ret, AMXC_VAR_ID_CSTRING);

    amxd_status_t sd = amxd_function_defer(func, &id, ret, NULL, NULL);
    when_failed_trace(sd, error, ERROR, "failed to defer");

    du = calloc(1, sizeof(deferred_userdata_t));
    when_null_trace(du, error, ERROR, "Alloc error");
    du->deferred = true;
    du->deferid = id;

    when_failed_trace(send_dataset_tlvs_request(du, false), error, ERROR, "Cannot send request");
    status = amxd_status_deferred;
    return status;
error:
    free(du);
    return status;
}

amxd_status_t _MLE_setPendingDataset(UNUSED amxd_object_t* obj,
                                     UNUSED amxd_function_t* func,
                                     amxc_var_t* args,
                                     amxc_var_t* ret) {
    deferred_userdata_t* du = NULL;
    amxd_status_t status = amxd_status_unknown_error;
    uint64_t id = 0;
    const char* tlvs = GET_CHAR(args, "tlvs");

    amxd_status_t sd = amxd_function_defer(func, &id, ret, NULL, NULL);
    when_failed_trace(sd, error, ERROR, "failed to defer");

    du = calloc(1, sizeof(deferred_userdata_t));
    when_null_trace(du, error, ERROR, "Alloc error");
    du->deferred = true;
    du->deferid = id;

    when_failed_trace(send_dataset_put_request(tlvs, false, du), error, ERROR, "Cannot send request");
    status = amxd_status_deferred;
    return status;
error:
    free(du);
    return status;
}

amxd_status_t _Thread_PollTopology(UNUSED amxd_object_t* obj,
                                   UNUSED amxd_function_t* func,
                                   UNUSED amxc_var_t* args,
                                   UNUSED amxc_var_t* ret) {
    amxd_status_t status = amxd_status_unknown_error;

    send_topology_request();

    status = amxd_status_ok;
    return status;
}

