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
#include <string.h>
#include <sys/socket.h>
#include <errno.h>

#include <sys/types.h>
#include <sys/stat.h>

#include <debug/sahtrace.h>
#include <debug/sahtrace_macros.h>

#include <yajl/yajl_gen.h>
#include <yajl/yajl_parse.h>

#include <amxc/amxc_string.h>
#include <amxc/amxc_variant_type.h>
#include <amxj/amxj_variant.h>

#include "thread.h"
#include "dm.h"
#include "dm_radio.h"
#include "curl.h"
#include "rest.h"

#define ME "thread"

struct deferred_function_data_t {
    struct chunk_t* chunk;
    struct deferred_userdata_t* du;
};

static void handle_generic_response(void* userdata, long httpcode) {
    int ret = 0;
    amxc_var_t var;
    amxd_status_t status = amxd_status_ok;
    struct deferred_function_data_t* df = (struct deferred_function_data_t*) userdata;
    struct deferred_userdata_t* du = NULL;
    struct chunk_t* data = NULL;

    amxc_var_init(&var);

    when_null_trace(df, clean, ERROR, "df is NULL");
    data = df->chunk;
    when_null_trace(data, clean, ERROR, "data is NULL");
    when_null_trace(data->memory, clean, ERROR, "No data received");
    du = df->du;

    ret = amxc_var_set(jstring_t, &var, data->memory);
    if(!ret && (httpcode != HTTP_OK)) {
        //try to retrieve the error string
        ret = amxc_var_set(cstring_t, &var, data->memory);
    }
    when_failed_trace(ret, clean, WARNING, "Could not parse retrieved json [%d]", ret);

    if(du && du->deferred) {
        amxd_status_t s = amxd_function_deferred_done(du->deferid, status, NULL, &var);
        SAH_TRACE_INFO("Handling deferred function [%" PRIu64 "][%d]", du->deferid, s);
    } else {
        SAH_TRACE_INFO("Handling response [%ld] [%s]", httpcode, amxc_var_constcast(cstring_t, &var));
    }

clean:
    if(data) {
        free(data->memory);
    }
    free(df);
    amxc_var_clean(&var);
    free(du);
    free(data);
    return;
}

static void handle_dataset_response(void* userdata, const char* type, long httpcode) {
    int ret = 0;
    amxd_object_t* spobj = NULL;
    amxd_status_t s = amxd_status_ok;
    amxd_trans_t trans;
    amxc_string_t str;
    amxc_var_t var;
    amxc_var_t hvar;
    amxc_var_t* hvar2;
    amxc_var_t* secpol = NULL;
    struct chunk_t* data = (struct chunk_t*) userdata;

    amxc_var_init(&var);
    amxc_var_init(&hvar);

    when_null_trace(data->memory, clean, ERROR, "No data received");

    if(httpcode == HTTP_OK) {
        amxd_object_t* ds = NULL;
        ret = amxc_var_set(jstring_t, &var, data->memory);
        when_failed_trace(ret, clean, WARNING, "Could not parse retrieved json [%d]", ret);
        ret = amxc_var_convert(&hvar, &var, AMXC_VAR_ID_HTABLE);
        if(!strcmp(type, "active")) {
            hvar2 = &hvar;
        } else {
            // in case of pending dataset there's an extra layer of depth,
            // confusingly the pending datset is subobject "ActiveDataset"
            // (this naming is due to the pending dataset being a combination of parameters
            //  as defined in the active dataset + some extra params, like 'delay')
            hvar2 = GET_ARG(&hvar, "ActiveDataset");
        }

        when_failed_trace(ret, clean, WARNING, "Could not convert json variant");

        create_dm_instance(MLE_PATH ".Dataset", type);
        ds = amxd_dm_findf(thread_get_dm(), "%s.Dataset.%s", MLE_PATH, type);
        amxd_trans_init(&trans);
        amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
        amxd_trans_select_object(&trans, ds);
        amxd_trans_set_value(cstring_t, &trans, "Status", type);
        amxd_trans_set_value(cstring_t, &trans, "NetworkKey", GET_CHAR(hvar2, "NetworkKey"));
        amxd_trans_set_value(cstring_t, &trans, "NetworkName", GET_CHAR(hvar2, "NetworkName"));
        amxd_trans_set_value(cstring_t, &trans, "ExtendedPanID", GET_CHAR(hvar2, "ExtPanId"));
        amxd_trans_set_value(cstring_t, &trans, "MeshLocalPrefix", GET_CHAR(hvar2, "MeshLocalPrefix"));
        amxd_trans_set_value(uint16_t, &trans, "PanID", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(hvar2, "PanId")));
        amxd_trans_set_value(uint16_t, &trans, "Channel", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(hvar2, "Channel")));
        amxd_trans_set_value(cstring_t, &trans, "PSKc", GET_CHAR(hvar2, "PSKc"));
        amxd_trans_set_value(uint32_t, &trans, "ChannelMask", (uint32_t) amxc_var_constcast(int64_t, GET_ARG(hvar2, "ChannelMask")));
        amxc_var_t* delay = GET_ARG(&hvar, "Delay");
        if(delay) {
            amxd_trans_set_value(uint32_t, &trans, "DelayTimer", (uint32_t) amxc_var_constcast(int64_t, delay));
        }
        spobj = amxd_object_findf(ds, "SecurityPolicy");
        amxd_trans_select_object(&trans, spobj);
        secpol = GET_ARG(hvar2, "SecurityPolicy");
        amxc_string_init(&str, 0);
        amxc_string_appendf(&str, "%s", GET_BOOL(secpol, "ObtainNetworkKey") ? "o" : "");
        amxc_string_appendf(&str, "%s", GET_BOOL(secpol, "NativeCommissioning") ? "n" : "");
        amxc_string_appendf(&str, "%s", GET_BOOL(secpol, "Routers") ? "r" : "");
        amxc_string_appendf(&str, "%s", GET_BOOL(secpol, "ExternalCommissioning") ? "c" : "");
        amxc_string_appendf(&str, "%s", GET_BOOL(secpol, "CommercialCommissioning") ? "C" : "");
        amxc_string_appendf(&str, "%s", GET_BOOL(secpol, "AutonomousEnrollment") ? "e" : "");
        amxc_string_appendf(&str, "%s", GET_BOOL(secpol, "NonCcmRouters") ? "R" : "");
        amxd_trans_set_value(cstring_t, &trans, "Flags", amxc_string_get(&str, 0));
        amxc_string_clean(&str);
        amxd_trans_set_value(uint16_t, &trans, "RotationTime", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(secpol, "RotationTime")));
        s = amxd_trans_apply(&trans, thread_get_dm());
        amxd_trans_clean(&trans);
        when_failed_trace(s, clean, WARNING, "Transaction failed [%d]", s);
    } else if(httpcode == HTTP_NO_CONTENT) {
        // A "204 No content" response is returned when the dataset is empty,
        // so possibly it got just removed, so we must check to delete it if it still exists in the DM.
        // This is a typical scenario for when the pending dataset delay timer expires,
        // so the pending dataset becomes the active dataset, so the pending dataset must be removed.
        amxd_object_t* dstmpl = amxd_dm_findf(thread_get_dm(), "%s.Dataset", MLE_PATH);
        amxd_object_t* ds = amxd_object_findf(dstmpl, "%s", type);
        if(ds) {
            amxd_trans_init(&trans);
            amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
            amxd_trans_select_object(&trans, dstmpl);
            amxd_trans_del_inst(&trans, amxd_object_get_index(ds), NULL);
            s = amxd_trans_apply(&trans, thread_get_dm());
            amxd_trans_clean(&trans);
            when_failed_trace(s, clean, WARNING, "Transaction failed [%d]", s);
        }
    }

clean:
    free(data->memory);
    amxc_var_clean(&hvar);
    amxc_var_clean(&var);
    free(userdata);
}

static void handle_active_dataset_response(void* userdata, long httpcode) {
    handle_dataset_response(userdata, "active", httpcode);
}

static void handle_pending_dataset_response(void* userdata, long httpcode) {
    handle_dataset_response(userdata, "pending", httpcode);
}

void send_dataset_request(void) {
    struct chunk_t* data1 = calloc(1, sizeof(struct chunk_t));
    struct chunk_t* data2 = calloc(1, sizeof(struct chunk_t));
    when_null_trace(data1, exit, ERROR, "Alloc error");
    when_null_trace(data2, exit, ERROR, "Alloc error");
    SAH_TRACE_INFO("Sending dataset request");
    send_http_request(REST_SERVER REST_NODE_DATASET_ACTIVE, handle_active_dataset_response, data1);
    send_http_request(REST_SERVER REST_NODE_DATASET_PENDING, handle_pending_dataset_response, data2);
    return;
exit:
    free(data1);
    free(data2);
    return;
}

amxd_status_t send_dataset_put_request(const char* tlvs, bool active, deferred_userdata_t* du) {
    struct chunk_t* data = calloc(1, sizeof(struct chunk_t));
    struct deferred_function_data_t* df = calloc(1, sizeof(struct deferred_function_data_t));
    when_null_trace(data, error, ERROR, "Alloc error");
    when_null_trace(df, error, ERROR, "Alloc error");
    df->chunk = data;
    df->du = du;
    if(active) {
        send_http_put_request(REST_SERVER REST_NODE_DATASET_ACTIVE, tlvs, handle_generic_response, data, df);
    } else {
        send_http_put_request(REST_SERVER REST_NODE_DATASET_PENDING, tlvs, handle_generic_response, data, df);
    }
    return amxd_status_ok;
error:
    free(data);
    free(df);
    return amxd_status_unknown_error;
}

void send_dataset_put_json_request(const char* jsonstring, bool active) {
    if(active) {
        send_http_put_json_request(REST_SERVER REST_NODE_DATASET_ACTIVE, jsonstring, NULL, NULL);
    } else {
        send_http_put_json_request(REST_SERVER REST_NODE_DATASET_PENDING, jsonstring, NULL, NULL);
    }
}

static void handle_dataset_tlvs_response(void* userdata, long httpcode) {
    (void) httpcode;
    int ret = 0;
    struct deferred_function_data_t* df = (struct deferred_function_data_t*) userdata;
    struct chunk_t* data = NULL;
    struct deferred_userdata_t* du = NULL;
    amxc_var_t var;
    amxc_var_init(&var);

    when_null_trace(df, clean2, ERROR, "df is NULL");
    data = df->chunk;
    when_null_trace(data, clean2, ERROR, "data is NULL");
    du = df->du;
    when_null_trace(du, clean1, ERROR, "du is NULL");
    when_null_trace(data->memory, clean1, ERROR, "No data received");
    ret = amxc_var_set(cstring_t, &var, data->memory);
    when_failed_trace(ret, clean1, ERROR, "Could not read retrieved data [%d]: %s", ret, data->memory);

    if(du->deferred) {
        amxd_status_t s = amxd_function_deferred_done(du->deferid, amxd_status_ok, NULL, &var);
        SAH_TRACE_INFO("Handling deferred function [%" PRIu64 "][%d]", du->deferid, s);
    }

clean1:
    free(data->memory);
clean2:
    free(df);
    amxc_var_clean(&var);
    free(du);
    free(data);
}

amxd_status_t send_dataset_tlvs_request(deferred_userdata_t* du, bool active) {
    struct chunk_t* data = calloc(1, sizeof(struct chunk_t));
    struct deferred_function_data_t* df = calloc(1, sizeof(struct deferred_function_data_t));
    when_null_trace(data, error, ERROR, "Alloc error");
    when_null_trace(df, error, ERROR, "Alloc error");
    df->chunk = data;
    df->du = du;
    const char* url = NULL;
    if(active) {
        url = REST_SERVER REST_NODE_DATASET_ACTIVE;
    } else {
        url = REST_SERVER REST_NODE_DATASET_PENDING;
    }
    send_http_request_with_header(url, handle_dataset_tlvs_response, "Accept: text/plain", data, df);
    return amxd_status_ok;
error:
    free(data);
    free(df);
    return amxd_status_unknown_error;
}

static void handle_nodeinfo_response(void* userdata, long httpcode) {
    int ret = 0;
    amxc_var_t var;
    amxc_var_t hvar;
    struct chunk_t* data = (struct chunk_t*) userdata;

    amxc_var_init(&var);
    amxc_var_init(&hvar);

    when_true_trace(httpcode != HTTP_OK, clean2, ERROR, "HTTP response [%ld]", httpcode);
    when_null_trace(data, clean2, ERROR, "Data is null");
    when_null_trace(data->memory, clean, ERROR, "No data received");
    ret = amxc_var_set(jstring_t, &var, data->memory);
    when_failed_trace(ret, clean, ERROR, "Could not parse retrieved json [%d]: %s", ret, data->memory);
    ret = amxc_var_convert(&hvar, &var, AMXC_VAR_ID_HTABLE);

    if(ret == amxd_status_ok) {
        amxd_object_t* ld = amxd_dm_findf(thread_get_dm(), "%s.%s", MLE_PATH, "LeaderData");
        amxd_status_t s = amxd_status_ok;
        amxd_trans_t trans;
        amxd_trans_init(&trans);
        amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
        amxd_trans_select_object(&trans, ld);
        amxc_var_t* leaderdata = GET_ARG(&hvar, "LeaderData");
        amxd_trans_set_value(uint32_t, &trans, "PartitionID", (uint32_t) amxc_var_constcast(int64_t, GET_ARG(leaderdata, "PartitionId")));
        amxd_trans_set_value(uint16_t, &trans, "Weighting", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(leaderdata, "Weighting")));
        amxd_trans_set_value(uint16_t, &trans, "DataVersion", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(leaderdata, "DataVersion")));
        amxd_trans_set_value(uint16_t, &trans, "StableDataVersion", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(leaderdata, "StableDataVersion")));
        amxd_trans_set_value(uint16_t, &trans, "LeaderRouterID", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(leaderdata, "LeaderRouterId")));
        s = amxd_trans_apply(&trans, thread_get_dm());
        amxd_trans_clean(&trans);
        if(s != amxd_status_ok) {
            SAH_TRACE_WARNING("Transaction failed [%d]", s);
        }

        amxd_object_t* nodetempl = amxd_dm_findf(thread_get_dm(), "%s.%s", THREAD_DM, NODE);
        const char nodekey[] = "br1";
        amxd_object_t* node = amxd_object_findf(nodetempl, nodekey);
        if(!node) {
            amxd_trans_init(&trans);
            amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
            amxd_trans_select_object(&trans, nodetempl);
            amxd_trans_add_inst(&trans, 0, nodekey);
            amxd_trans_set_value(cstring_t, &trans, "Alias", nodekey);
            s = amxd_trans_apply(&trans, thread_get_dm());
            amxd_trans_clean(&trans);

            if(s != amxd_status_ok) {
                SAH_TRACE_WARNING("Transaction failed [%d]", s);
            }
            node = amxd_object_findf(nodetempl, "%s", nodekey);
        }
        amxd_trans_init(&trans);
        amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
        amxd_trans_select_object(&trans, node);
        amxd_trans_set_value(cstring_t, &trans, "ExtendedMAC", GET_CHAR(&hvar, "ExtAddress"));
        const char* state = GET_CHAR(&hvar, "State");
        bool connected = state && (!strcmp(state, "leader") || !strcmp(state, "router") || !strcmp(state, "child"));
        amxd_trans_set_value(bool, &trans, "Connected", connected);
        amxd_trans_set_value(cstring_t, &trans, "MLEReference", DEVICE_DM "." MLE_PATH);
        s = amxd_trans_apply(&trans, thread_get_dm());
        amxd_trans_clean(&trans);
        if(s != amxd_status_ok) {
            SAH_TRACE_WARNING("Transaction failed [%d]", s);
        }

        set_dm_param(BR_PATH, "BorderAgentID", GET_CHAR(&hvar, "BaId"));
        set_dm_param(MLE_PATH, "Status", connected ? "Up" : "Down");
        if(connected) {
            // Due to a bug in in OTBR, after relaunching the process the MLE might be activated,
            // even though it was previously set to inactive.
            // We switch to Enabled here to remain in sync.
            set_dm_param_bool(MLE_PATH, "Enable", true);
        }
    }

clean:
    free(data->memory);
clean2:
    free(data);
    amxc_var_clean(&var);
    amxc_var_clean(&hvar);
    return;
}

void send_nodeinfo_request(void) {
    struct chunk_t* data = calloc(1, sizeof(struct chunk_t));
    when_null_trace(data, exit, ERROR, "Alloc error");
    SAH_TRACE_INFO("Sending node request");
    send_http_request(REST_SERVER REST_NODE, handle_nodeinfo_response, data);
exit:
    return;
}

static void handle_coprocessorinfo_response(void* userdata, long httpcode) {
    int ret = 0;
    struct chunk_t* data = (struct chunk_t*) userdata;
    amxc_var_t var;
    amxc_var_init(&var);

    when_true_trace(httpcode != HTTP_OK, clean2, ERROR, "HTTP response [%ld]", httpcode);
    when_null_trace(data, clean2, ERROR, "No data received");
    when_null_trace(data->memory, clean2, ERROR, "No data received");
    ret = amxc_var_set(cstring_t, &var, data->memory);
    when_failed_trace(ret, clean1, ERROR, "Could not parse retrieved data [%d]", ret);

    const char* varstr = amxc_var_constcast(cstring_t, &var);
    const char* fwstr = varstr;
    // remove start and end quotes from firmware version string
    if((varstr[0] == '"') && (varstr[strlen(varstr) - 1] == '"')) {
        fwstr = calloc(1, strlen(varstr));
        when_null_trace(fwstr, clean1, ERROR, "Alloc error");
        strncpy((char*) fwstr, varstr + 1, strlen(varstr) - 2);
    }
    SAH_TRACE_INFO("Get coprocessor firmware version [%s]", fwstr);

    amxd_object_t* obj = amxd_dm_findf(thread_get_dm(), "%s", RADIO_PATH);
    amxd_status_t s = amxd_status_ok;
    amxd_trans_t trans;
    amxd_trans_init(&trans);
    amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
    amxd_trans_select_object(&trans, obj);
    amxd_trans_set_value(cstring_t, &trans, "FirmwareVersion", fwstr);
    s = amxd_trans_apply(&trans, thread_get_dm());
    amxd_trans_clean(&trans);
    if(s != amxd_status_ok) {
        SAH_TRACE_WARNING("Transaction failed [%d]", s);
    }
    if(fwstr != varstr) {
        free((void*) fwstr);
    }

clean1:
    free(data->memory);
clean2:
    amxc_var_clean(&var);
    free(data);
}

void send_coprocessorinfo_request(void) {
    struct chunk_t* data = calloc(1, sizeof(struct chunk_t));
    when_null_trace(data, exit, ERROR, "Alloc error");
    SAH_TRACE_INFO("Sending coprocessor info request");
    send_http_request(REST_SERVER REST_NODE_COPROCESSOR_VERSION, handle_coprocessorinfo_response, data);
exit:
    return;
}

void send_thread_set_state_request(bool enable) {
    struct chunk_t* data = calloc(1, sizeof(struct chunk_t));
    struct deferred_function_data_t* df = calloc(1, sizeof(struct deferred_function_data_t));
    when_null_trace(data, error, ERROR, "Alloc error");
    when_null_trace(df, error, ERROR, "Alloc error");
    df->chunk = data;
    df->du = NULL;
    send_http_put_request(REST_SERVER REST_NODE_STATE, (enable ? "\"enable\"" : "\"disable\""), handle_generic_response, data, df);
    return;
error:
    free(data);
    free(df);
    return;
}

void init_rest(void) {
    init_dm_radio();
    create_dm_instance(THREAD_DM "." MLE, MLE_NAME);
    create_dm_instance(THREAD_DM "." BORDERROUTER, BR_NAME);
    set_dm_param(BR_PATH, "MLEReference", DEVICE_DM "." MLE_PATH);
    set_dm_param(MLE_PATH, "LowerLayers", DEVICE_DM "." RADIO_PATH);
}

