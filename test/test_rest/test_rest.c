/****************************************************************************
**
** SPDX-License-Identifier: BSD-2-Clause-Patent
**
** SPDX-FileCopyrightText: Copyright (c) 2024 SoftAtHome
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
#include <setjmp.h>
#include <stdarg.h>
#include <string.h>
#include <cmocka.h>
#include <yajl/yajl_gen.h>
#include <yajl/yajl_parse.h>
#include <amxc/amxc.h>
#include <amxp/amxp.h>
#include <amxd/amxd_dm.h>
#include <amxd/amxd_transaction.h>
#include <amxd/amxd_object.h>
#include <amxo/amxo.h>
#include <amxj/amxj_variant.h>

#include "thread.h"
#include "dm.h"
#include "curl.h"
#include "rest.h"
#include "topology.h"

#include "test_rest.h"

#define UNUSED __attribute__((unused))

void __wrap_send_http_request(const char* url, httpreq_cb_fn_t func, struct chunk_t* userdata);

static amxd_dm_t datamodel;
static amxo_parser_t parser;
int test_rest_setup(UNUSED void** state) {
    int res = 0;
    amxd_object_t* root_obj = NULL;
    assert_int_equal(amxd_dm_init(&datamodel), amxd_status_ok);
    assert_int_equal(amxo_parser_init(&parser), 0);
    root_obj = amxd_dm_get_root(&datamodel);
    assert_int_equal(amxo_parser_parse_file(&parser, "testdm.odl", root_obj), 0);
    return res;
}
int test_rest_teardown(UNUSED void** state) {
    int res = 0;
    /* workaround memleak */
    amxd_object_t* radioobj = amxd_dm_findf(thread_get_dm(), "%s", "Thread.Radio.1.");
    free(radioobj->priv);
    radioobj->priv = NULL;

    amxo_parser_clean(&parser);
    amxd_dm_clean(&datamodel);
    return res;
}
static void print_variant(amxc_var_t* var) {
    amxc_var_t var_copy;
    amxc_var_init(&var_copy);
    amxc_var_convert(&var_copy, var, AMXC_VAR_ID_JSON);
    const char* cstr = amxc_var_constcast(jstring_t, &var_copy);
    printf("=> %s\n", cstr);
    amxc_var_clean(&var_copy);
}

char* get_output(void) {
    return (char*) mock();
}

void __wrap_send_http_request(const char* url, httpreq_cb_fn_t func, struct chunk_t* userdata) {
    printf("mocked send_http_request()\n");
    userdata->memory = strdup(get_output());
    func(userdata, 200);
}

amxd_dm_t* PRIVATE __wrap_thread_get_dm(void) {
    printf("mocked thread_get_dm()\n");
    return &datamodel;
}

void test_rest_init(UNUSED void** state) {
    printf("TEST INIT\n");
    init_rest();
    amxd_object_t* radioobj = amxd_dm_findf(thread_get_dm(), "%s", "Thread.Radio.1.");
    assert_non_null(radioobj);
}
void test_rest_fwversion(UNUSED void** state) {
    printf("TEST 1\n");
    const char* fwset = "\"SL-OPENTHREAD/2.4.5.0_GitHub-797150858; EFR32; Dec  2 2024 17:53:27\"";
    will_return(get_output, fwset);
    send_coprocessorinfo_request();
    amxd_object_t* radioobj = amxd_dm_findf(thread_get_dm(), "%s", "Thread.Radio.1.");
    char* fwget = amxd_object_get_value(cstring_t, radioobj, "FirmwareVersion", NULL);
    assert_non_null(fwget);
    assert_int_equal(strncmp(fwset + 1, fwget, strlen(fwget)), 0);
    free(fwget);
    printf("=> TEST 1: OK\n");
}

void test_rest_nodeinfo(UNUSED void** state) {
    printf("TEST 2\n");
    const char* node_response = "{\n"
        "\t\"BaId\": \"CB55F987D048E2392D72BB256AFDAC68\",\n"
        "\t\"State\": \"disabled\",\n"
        "\t\"NumOfRouter\": 0,\n"
        "\t\"RlocAddress\": \"fd19:fe5b:5c8b:d9e2:0:ff:fe00:0\",\n"
        "\t\"ExtAddress\": \"D608258AA17B2B17\",\n"
        "\t\"NetworkName\": \"OpenThread-abb2\",\n"
        "\t\"Rloc16\": 65534,\n"
        "\t\"LeaderData\": {\n"
        "\t\t\"PartitionId\": 0,\n"
        "\t\t\"Weighting\": 0,\n"
        "\t\t\"DataVersion\": 0,\n"
        "\t\t\"StableDataVersion\": 0,\n"
        "\t\t\"LeaderRouterId\": 0\n"
        "\t},\n"
        "\t\"ExtPanId\": \"57E60F9587F16E78\"\n"
        "}";
    will_return(get_output, node_response);
    send_nodeinfo_request();
    amxd_object_t* obj = amxd_dm_findf(thread_get_dm(), "%s", "Thread.BorderRouter.1.");
    char* value = amxd_object_get_value(cstring_t, obj, "BorderAgentID", NULL);
    assert_non_null(value);
    assert_int_equal(strcmp(value, "CB55F987D048E2392D72BB256AFDAC68"), 0);
    free(value);
    printf("=> TEST 2: OK\n");
}

void test_rest_dataset(UNUSED void** state) {
    printf("TEST 3\n");

    const char* dataset_response = "{\n"
        "\t\"ActiveTimestamp\": {\n"
        "\t\t\"Seconds\": 1,\n"
        "\t\t\"Ticks\": 0,\n"
        "\t\t\"Authoritative\": false\n"
        "\t},\n"
        "\t\"NetworkKey\": \"FCEEF10A9A30574E5AC33FE2B10DF7D9\",\n"
        "\t\"NetworkName\": \"OpenThread-abb2\",\n"
        "\t\"ExtPanId\": \"57E60F9587F16E78\",\n"
        "\t\"MeshLocalPrefix\": \"fd19:fe5b:5c8b:d9e2::/64\",\n"
        "\t\"PanId\": 43954,\n"
        "\t\"Channel\": 13,\n"
        "\t\"PSKc\": \"7D8AD0115132C56DB67E2A8DDB9C3AC3\",\n"
        "\t\"SecurityPolicy\": {\n"
        "\t\t\"RotationTime\": 672,\n"
        "\t\t\"ObtainNetworkKey\": true,\n"
        "\t\t\"NativeCommissioning\": true,\n"
        "\t\t\"Routers\": true,\n"
        "\t\t\"ExternalCommissioning\": true,\n"
        "\t\t\"CommercialCommissioning\": false,\n"
        "\t\t\"AutonomousEnrollment\": false,\n"
        "\t\t\"NetworkKeyProvisioning\": false,\n"
        "\t\t\"TobleLink\": true,\n"
        "\t\t\"NonCcmRouters\": false\n"
        "\t},\n"
        "\t\"ChannelMask\": 134215680\n"
        "}";

    will_return(get_output, dataset_response);
    will_return(get_output, "");
    send_dataset_request();
    amxd_object_t* obj = amxd_dm_findf(thread_get_dm(), "%s", "Thread.MLE.1.Dataset.1");
    char* value = amxd_object_get_value(cstring_t, obj, "NetworkKey", NULL);
    assert_non_null(value);
    assert_int_equal(strcmp(value, "FCEEF10A9A30574E5AC33FE2B10DF7D9"), 0);
    free(value);
    printf("=> TEST 3: OK\n");
}

void test_rest_topology(UNUSED void** state) {
    printf("TEST 4\n");
    const char* topology_response = "[{\n"
        "\t\"ExtAddress\": \"FEF83CF2A1791AC4\",\n"
        "\t\"Rloc16\": 35840,\n"
        "\t\"Mode\": {\n"
        "\t\t\"RxOnWhenIdle\": 1,\n"
        "\t\t\"DeviceType\": 1,\n"
        "\t\t\"NetworkData\": 1\n"
        "\t},\n"
        "\t\"Connectivity\": {\n"
        "\t\t\"ParentPriority\": 0,\n"
        "\t\t\"LinkQuality3\": 0,\n"
        "\t\t\"LinkQuality2\": 0,\n"
        "\t\t\"LinkQuality1\": 1,\n"
        "\t\t\"LeaderCost\": 4,\n"
        "\t\t\"IdSequence\": 150,\n"
        "\t\t\"ActiveRouters\": 2,\n"
        "\t\t\"SedBufferSize\": 1280,\n"
        "\t\t\"SedDatagramCount\": 1\n"
        "\t},\n"
        "\t\"Route\": {\n"
        "\t\t\"IdSequence\": 150,\n"
        "\t\t\"RouteData\": [{\n"
        "\t\t\t\"RouteId\": 4,\n"
        "\t\t\t\"LinkQualityOut\": 1,\n"
        "\t\t\t\"LinkQualityIn\": 1,\n"
        "\t\t\t\"RouteCost\": 4\n"
        "\t\t}, {\n"
        "\t\t\t\"RouteId\": 35,\n"
        "\t\t\t\"LinkQualityOut\": 0,\n"
        "\t\t\t\"LinkQualityIn\": 0,\n"
        "\t\t\t\"RouteCost\": 1\n"
        "\t\t}]\n"
        "\t},\n"
        "\t\"LeaderData\": {\n"
        "\t\t\"PartitionId\": 1729296088,\n"
        "\t\t\"Weighting\": 64,\n"
        "\t\t\"DataVersion\": 249,\n"
        "\t\t\"StableDataVersion\": 237,\n"
        "\t\t\"LeaderRouterId\": 4\n"
        "\t},\n"
        "\t\"NetworkData\": \"08040B026B9803140040FD2247D418ED00010702114005048C00F1000B1980015D0D148C00FD19FE5B5C8BD9E202BFCC12DADEAE7AD12003080007FC01038C00100B0E8101010D098C003A000500000E10\",\n"
        "\t\"IP6AddressList\": [\"fd19:fe5b:5c8b:d9e2:0:ff:fe00:fc11\", \"fd19:fe5b:5c8b:d9e2:0:ff:fe00:fc10\", \"fd19:fe5b:5c8b:d9e2:0:ff:fe00:fc38\", \"fd19:fe5b:5c8b:d9e2:0:ff:fe00:8c00\", \"fd19:fe5b:5c8b:d9e2:2bf:cc12:dade:ae7a\", \"fe80::fcf8:3cf2:a179:1ac4\", \"fd22:47d4:18ed:1:32e:c561:2dcd:3faa\"],\n"
        "\t\"MACCounters\": {\n"
        "\t\t\"IfInUnknownProtos\": 0,\n"
        "\t\t\"IfInErrors\": 0,\n"
        "\t\t\"IfOutErrors\": 2,\n"
        "\t\t\"IfInUcastPkts\": 127,\n"
        "\t\t\"IfInBroadcastPkts\": 93,\n"
        "\t\t\"IfInDiscards\": 36,\n"
        "\t\t\"IfOutUcastPkts\": 43,\n"
        "\t\t\"IfOutBroadcastPkts\": 430,\n"
        "\t\t\"IfOutDiscards\": 2\n"
        "\t},\n"
        "\t\"ChildTable\": [],\n"
        "\t\"ChannelPages\": \"00\"\n"
        "}]";

    will_return(get_output, topology_response);
    send_topology_request();
    amxd_object_t* obj = amxd_dm_findf(thread_get_dm(), "%s", "Thread.MLE.1.AssociatedNode.1");
    char* value = amxd_object_get_value(cstring_t, obj, "ExtendedMAC", NULL);
    printf("value: [%s]\n", value);
    assert_non_null(value);
    assert_int_equal(strcmp(value, "FEF83CF2A1791AC4"), 0);
    free(value);
    obj = amxd_dm_findf(thread_get_dm(), "%s", "Thread.MLE.1.AssociatedNode.1.IPv6Address.1");
    value = amxd_object_get_value(cstring_t, obj, "IPAddress", NULL);
    printf("value: [%s]\n", value);
    assert_non_null(value);
    assert_int_equal(strcmp(value, "fd19:fe5b:5c8b:d9e2:0:ff:fe00:fc11"), 0);
    free(value);
    printf("=> TEST 4: OK\n");
}
