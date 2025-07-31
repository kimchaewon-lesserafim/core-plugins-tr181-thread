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
#include <string.h>
#include <curl/curl.h>

#include <debug/sahtrace.h>
#include <debug/sahtrace_macros.h>

#include <yajl/yajl_gen.h>
#include <yajl/yajl_parse.h>

#include <amxc/amxc_string.h>
#include <amxc/amxc_variant_type.h>
#include <amxj/amxj_variant.h>


#include "thread.h"
#include "dm.h"
#include "curl.h"
#include "rest.h"
#include "otbr.h"
#include "topology.h"

#define ME "thread"

#define NODE_KEY_SIZE 18  // 16 + underscore + null terminator
#define RLOC16_CHILD_ID_BITSIZE 9
#define RLOC16_RESERVED_BITSIZE 1
#define RLOC16_ROUTER_ID_BITMASK 0xfc00

static void add_neighbor_instance(amxd_object_t* srcnode, amxd_object_t* destnode) {
    char* path = NULL;
    amxd_object_t* neighbortempl = amxd_object_findf(srcnode, "Neighbor");
    char* dest_extaddr = amxd_object_get_value(cstring_t, destnode, "ExtendedMAC", NULL);
    amxd_object_t* neighborobj = amxd_object_findf(neighbortempl, "[NodeReference=='Thread.MLE.mle1.AssociatedNode._%s']", dest_extaddr);
    amxd_trans_t trans;
    amxd_trans_init(&trans);
    amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
    if(neighborobj == NULL) {
        amxd_trans_select_object(&trans, neighbortempl);
        amxd_trans_add_inst(&trans, 0, NULL);
    } else {
        amxd_trans_select_object(&trans, neighborobj);
    }
    path = amxd_object_get_path(destnode, AMXD_OBJECT_NAMED);
    amxd_trans_set_value(cstring_t, &trans, "NodeReference", path);
    amxd_status_t s = amxd_trans_apply(&trans, thread_get_dm());
    amxd_trans_clean(&trans);
    when_failed_trace(s, exit, ERROR, "Transaction neighbor failed [%d] %s", s, dest_extaddr);

exit:
    free(dest_extaddr);
    free(path);
}

static void add_linkmap_entry(amxc_var_t* linkmap, amxd_object_t* node1, amxd_object_t* node2) {
    char* key1 = NULL;
    char* key2 = NULL;
    char keycomb1[NODE_KEY_SIZE * 2] = {0};
    bool c = false;

    key1 = amxd_object_get_value(cstring_t, node1, "ExtendedMAC", NULL);
    when_null_trace(key1, error, ERROR, "Can't get MAC");
    key2 = amxd_object_get_value(cstring_t, node2, "ExtendedMAC", NULL);
    when_null_trace(key2, error, ERROR, "Can't get MAC");

    c = (strcmp(key1, key2) < 0);
    snprintf(keycomb1, sizeof(keycomb1), "%s_%s", (c ? key1 : key2), (c ? key2 : key1));
    amxc_var_add_key(bool, linkmap, keycomb1, true);

error:
    free(key1);
    free(key2);
}

static void handle_topology_children(amxd_object_t* parentnode, const amxc_var_t* children, const amxc_var_t* parent, amxc_var_t* linkmap) {
    uint16_t parent_rloc = (uint16_t) amxc_var_constcast(int64_t, GET_ARG(parent, "Rloc16"));
    when_null_trace(parentnode, exit, ERROR, "Can't find parent node");

    amxc_llist_for_each(it, amxc_var_constcast(amxc_llist_t, children)) {
        const amxc_var_t* child = amxc_var_from_llist_it(it);
        uint16_t childid = (uint16_t) amxc_var_constcast(int64_t, GET_ARG(child, "ChildId"));
        uint32_t child_rloc = (parent_rloc & RLOC16_ROUTER_ID_BITMASK) + childid;

        amxd_object_t* childnode = amxd_dm_findf(thread_get_dm(), "Thread.MLE.mle1.AssociatedNode.[Rloc16==%d]", child_rloc);
        if(childnode) {
            SAH_TRACE_INFO("Adding child link [0x%04x] [0x%02x]", child_rloc, childid);
            add_neighbor_instance(parentnode, childnode);
            //add_neighbor_instance(childnode, parentnode, "router");
            add_linkmap_entry(linkmap, parentnode, childnode);
        } else {
            SAH_TRACE_ERROR("Cannot add router-child link; child node not found [0x%04x] [0x%02x]", child_rloc, childid);
        }
    }
exit:
    return;
}

static void handle_topology_routerlinks(const amxc_var_t* dev, amxc_var_t* linkmap) {
    amxc_var_t* routedata = GET_ARG(GET_ARG(dev, "Route"), "RouteData");
    const char* extaddr = GET_CHAR(dev, "ExtAddress");
    amxd_object_t* srcnode = amxd_dm_findf(thread_get_dm(), "Thread.MLE.mle1.AssociatedNode.[ExtendedMAC=='%s']", extaddr);
    uint16_t rloc = (uint16_t) amxc_var_constcast(int64_t, GET_ARG(dev, "Rloc16"));

    when_null_trace(srcnode, exit, ERROR, "Can't find node [%s]", extaddr);

    amxc_llist_for_each(it, amxc_var_constcast(amxc_llist_t, routedata)) {
        const amxc_var_t* route = amxc_var_from_llist_it(it);
        uint16_t routeid = (uint16_t) amxc_var_constcast(int64_t, GET_ARG(route, "RouteId"));
        // In OTBR "route id" is used interchangeably with "router id" as used in the Thread spec
        // To get the router's RLOC16 from the "router id", the router id can be shifted left 10 bits
        // The child id for a router device is always zero
        //  RLOC16:  |0 1 2 3 4 5|6|7 8 9 0 1 2 3 4 5 6|
        //           | router id |R|      child id     |
        uint16_t rloc_from_routeid = routeid << (RLOC16_CHILD_ID_BITSIZE + RLOC16_RESERVED_BITSIZE);

        if(rloc < rloc_from_routeid) {
            // To avoid adding the same link twice, only create the link from the smaller rloc to the larger rloc.
            // Links to itself are avoided here since both rlocs need to be different.
            SAH_TRACE_INFO("Adding router link from rloc [0x%04x] to rloc [0x%04x]", rloc, rloc_from_routeid);
            amxd_object_t* destnode = amxd_dm_findf(thread_get_dm(), "Thread.MLE.mle1.AssociatedNode.[Rloc16==%d]", rloc_from_routeid);
            if(destnode) {
                add_neighbor_instance(srcnode, destnode);
                add_neighbor_instance(destnode, srcnode);
                add_linkmap_entry(linkmap, srcnode, destnode);
            } else {
                SAH_TRACE_ERROR("Cannot add router-router link from [0x%04x] to [0x%04x]", rloc, rloc_from_routeid);
            }
        }
    }
exit:
    return;
}


static void dm_removeInactive(const char* key, amxd_object_t* nodetempl) {
    amxd_object_t* node = amxd_object_findf(nodetempl, "[ExtendedMAC=='%s']", key);
    amxd_trans_t trans;
    amxd_status_t s;
    amxd_trans_init(&trans);
    amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
    amxd_trans_select_object(&trans, nodetempl);
    amxd_trans_del_inst(&trans, amxd_object_get_index(node), NULL);
    s = amxd_trans_apply(&trans, thread_get_dm());
    amxd_trans_clean(&trans);
    SAH_TRACE_INFO("Removing inactive device [%s] [%d] [0x%p]", key, s, node);
}

static void dm_checkLinks(amxd_object_t* node, amxc_var_t* linkmap) {
    amxd_object_t* neighbortempl = NULL;
    char* srckey = amxd_object_get_value(cstring_t, node, "ExtendedMAC", NULL);
    when_null_trace(srckey, exit, ERROR, "Invalid ExtAddress on [%s]", amxd_object_get_name(node, AMXD_OBJECT_NAMED));

    neighbortempl = amxd_object_findf(node, "Neighbor");
    amxd_object_for_each(instance, it, neighbortempl) {
        amxd_object_t* linkobj = amxc_container_of(it, amxd_object_t, it);
        char keycomb1[NODE_KEY_SIZE * 2] = {0};
        char* destref = amxd_object_get_value(cstring_t, linkobj, "NodeReference", NULL);
        when_null_trace(destref, exit, ERROR, "Invalid ExtAddress on [%s]", amxd_object_get_name(linkobj, AMXD_OBJECT_NAMED));
        const char* destkey = strrchr(destref, '.') + 2;
        bool c = (strcmp(srckey, destkey) < 0);
        snprintf(keycomb1, sizeof(keycomb1), "%s_%s", (c ? srckey : destkey), (c ? destkey : srckey));
        if(!GET_BOOL(linkmap, keycomb1)) {
            amxd_trans_t trans;
            amxd_status_t s;
            amxd_trans_init(&trans);
            amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
            amxd_trans_select_object(&trans, neighbortempl);
            amxd_trans_del_inst(&trans, amxd_object_get_index(linkobj), NULL);
            s = amxd_trans_apply(&trans, thread_get_dm());
            amxd_trans_clean(&trans);
            if(s != amxd_status_ok) {
                SAH_TRACE_WARNING("Cannot remove inactive link [%s] [%d]", keycomb1, s);
            } else {
                SAH_TRACE_INFO("Removing inactive link [%s] from [%s] [%d]", keycomb1, srckey, s);
            }
        }

        free(destref);
    }

exit:
    free(srckey);
}


static amxd_object_t* dev_getOrCreateNode(const char* extaddress) {
    amxd_trans_t trans;
    amxd_status_t s;
    char key[NODE_KEY_SIZE] = {0};
    snprintf(key, sizeof(key), "_%s", extaddress);
    amxd_object_t* nodes = amxd_dm_findf(thread_get_dm(), "Thread.MLE.mle1.AssociatedNode.");
    amxd_object_t* node = amxd_object_findf(nodes, "%s", key);
    if(!node) {
        amxd_trans_init(&trans);
        amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
        amxd_trans_select_object(&trans, nodes);
        amxd_trans_add_inst(&trans, 0, key);
        amxd_trans_set_value(cstring_t, &trans, "Alias", key);
        s = amxd_trans_apply(&trans, thread_get_dm());
        amxd_trans_clean(&trans);
        when_failed_trace(s, exit, WARNING, "node creation failed [%d]", s);
        node = amxd_object_findf(nodes, "%s", key);
    }
exit:
    return node;
}

static amxd_object_t* dev_getOrCreateRoute(amxd_object_t* routes, uint16_t routeid) {
    amxd_trans_t trans;
    amxd_status_t s;
    amxd_object_t* route = amxd_object_findf(routes, "%d", routeid);
    if(!route) {
        amxd_trans_init(&trans);
        amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
        amxd_trans_select_object(&trans, routes);
        amxd_trans_add_inst(&trans, routeid, NULL);
        s = amxd_trans_apply(&trans, thread_get_dm());
        amxd_trans_clean(&trans);
        when_failed_trace(s, exit, WARNING, "route creation failed [%d]", s);
        route = amxd_object_findf(routes, "%d", routeid);
    }
exit:
    return route;
}

static void dev_getMode(amxc_var_t* dev, amxc_string_t* mode) {
    amxc_var_t* modevar = GET_ARG(dev, "Mode");
    amxc_string_init(mode, 32);
    bool needcomma = false;
    if(amxc_var_constcast(int64_t, GET_ARG(modevar, "RxOnWhenIdle")) != 0) {
        amxc_string_appendf(mode, "%s", "RxOnWhenIdle");
        needcomma = true;
    }
    if(amxc_var_constcast(int64_t, GET_ARG(modevar, "DeviceType")) != 0) {
        amxc_string_appendf(mode, "%s%s", (needcomma? ",":""), "FullThreadDevice");
        needcomma = true;
    }
    if(amxc_var_constcast(int64_t, GET_ARG(modevar, "NetworkData")) != 0) {
        amxc_string_appendf(mode, "%s%s", (needcomma? ",":""), "FullNetworkData");
    }
}

static char* node_getMeshLocalPrefix(void) {
    amxd_object_t* ds = amxd_dm_findf(thread_get_dm(), "Thread.MLE.mle1.Dataset.active");
    return amxd_object_get_value(cstring_t, ds, "MeshLocalPrefix", NULL);
}

static void dev_setIPAddresses(amxc_var_t* dev, amxd_object_t* node) {
    amxd_trans_t trans;
    amxd_status_t s;

    // build current ipv6 list
    amxd_object_t* iptempl = amxd_object_findf(node, "IPv6Address");
    amxc_var_t ipv6map; // keep track of removed links
    amxc_var_init(&ipv6map);
    amxc_var_set_type(&ipv6map, AMXC_VAR_ID_HTABLE);

    amxd_object_for_each(instance, it, iptempl) {
        amxd_object_t* ipobj = amxc_container_of(it, amxd_object_t, it);
        const char* ip = amxd_object_get_value(cstring_t, ipobj, "IPAddress", NULL);
        amxc_var_add_key(bool, &ipv6map, ip, true);
        free((char*) ip);
    }

    // add ipv6 list
    const amxc_var_t* iplist = GET_ARG(dev, "IP6AddressList");
    amxc_llist_for_each(it, amxc_var_constcast(amxc_llist_t, iplist)) {
        const char* ip = amxc_var_constcast(cstring_t, amxc_var_from_llist_it(it));
        amxd_object_t* ipobj = amxd_object_findf(iptempl, "[IPAddress=='%s']", ip);
        if(ipobj == NULL) {
            amxd_trans_init(&trans);
            amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
            amxd_trans_select_object(&trans, iptempl);
            amxd_trans_add_inst(&trans, 0, NULL);
            amxd_trans_set_value(cstring_t, &trans, "IPAddress", ip);
            const char* type = "";
            char* meshlocalprefix = node_getMeshLocalPrefix();
            char* onlinkprefix = otbr_getOffMeshRoutableIpv6Prefix();
            if(!strncmp(ip, "fe80", 4)) {
                type = "LinkLocal";
            } else if(meshlocalprefix && (strlen(meshlocalprefix) >= 4) && (!strncmp(ip, meshlocalprefix, strlen(meshlocalprefix) - 4))) {
                type = "MeshLocal";
            } else if(onlinkprefix && (strlen(onlinkprefix) >= 4) && (!strncmp(ip, onlinkprefix, strlen(onlinkprefix) - 4))) {
                type = "Global";
            }
            amxd_trans_set_value(cstring_t, &trans, "Type", type);
            s = amxd_trans_apply(&trans, thread_get_dm());
            amxd_trans_clean(&trans);
            if(s != amxd_status_ok) {
                SAH_TRACE_WARNING("Transaction ip failed [%d] [%s]", s, type);
            }
            free(meshlocalprefix);
            free(onlinkprefix);
        }

        // remove confirmed ipv6 address from removal list
        amxc_var_t* el = amxc_var_get_key(&ipv6map, ip, AMXC_VAR_FLAG_DEFAULT);
        if(el != NULL) {
            amxc_var_take_it(el);
            amxc_var_delete(&el);
        }
    }

    // remove expired ipv6 addresses
    amxc_htable_for_each(it, amxc_var_constcast(amxc_htable_t, &ipv6map)) {
        const char* ip = amxc_htable_it_get_key(it);
        amxd_object_t* ipobj = amxd_object_findf(iptempl, "[IPAddress=='%s']", ip);
        amxd_trans_init(&trans);
        amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
        amxd_trans_select_object(&trans, iptempl);
        amxd_trans_del_inst(&trans, amxd_object_get_index(ipobj), NULL);
        s = amxd_trans_apply(&trans, thread_get_dm());
        amxd_trans_clean(&trans);
        if(s != amxd_status_ok) {
            SAH_TRACE_WARNING("Removing expired ip [%s] [%d]", ip, s);
        }
    }

    amxc_var_clean(&ipv6map);
}

static void dev_setRoutes(amxc_var_t* dev, amxd_object_t* node) {
    amxd_trans_t trans;
    amxd_status_t s;
    amxd_object_t* routetempl = amxd_object_findf(node, "Route");
    const amxc_var_t* routedata = GET_ARG(GET_ARG(dev, "Route"), "RouteData");
    amxc_llist_for_each(it, amxc_var_constcast(amxc_llist_t, routedata)) {
        const amxc_var_t* route = amxc_var_from_llist_it(it);
        uint16_t routeid = (uint16_t) amxc_var_constcast(int64_t, GET_ARG(route, "RouteId"));
        amxd_object_t* routeobj = dev_getOrCreateRoute(routetempl, routeid);
        amxd_trans_init(&trans);
        amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
        amxd_trans_select_object(&trans, routeobj);
        amxd_trans_set_value(uint16_t, &trans, "ID", routeid);
        amxd_trans_set_value(uint16_t, &trans, "PathCost", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(route, "RouteCost")));
        amxd_trans_set_value(uint16_t, &trans, "LQOut", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(route, "LinkQualityOut")));
        amxd_trans_set_value(uint16_t, &trans, "LQIn", (uint16_t) amxc_var_constcast(int64_t, GET_ARG(route, "LinkQualityIn")));
        s = amxd_trans_apply(&trans, thread_get_dm());
        amxd_trans_clean(&trans);
        if(s != amxd_status_ok) {
            SAH_TRACE_WARNING("Transaction route failed [%d]", s);
        }
    }
}

static void dm_addTopologyNode(amxc_var_t* dev) {
    amxd_trans_t trans;
    amxd_status_t s;
    const char* extaddress = GET_CHAR(dev, "ExtAddress");
    amxd_object_t* node = dev_getOrCreateNode(extaddress);
    amxc_string_t mode;
    amxc_ts_t now;

    amxc_ts_now(&now);
    dev_getMode(dev, &mode);

    uint16_t rloci = (uint16_t) amxc_var_constcast(int64_t, GET_ARG(dev, "Rloc16"));
    SAH_TRACE_INFO("Adding node rloc [0x%04x]", rloci);

    uint16_t routerid = rloci >> 10;
    amxc_var_add_key(uint16_t, dev, "RouterId", routerid);
    uint16_t leaderrouterid = (uint16_t) amxc_var_constcast(int64_t, GET_ARG(GET_ARG(dev, "LeaderData"), "LeaderRouterId"));

    amxd_trans_init(&trans);
    amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
    amxd_trans_select_object(&trans, node);
    amxd_trans_set_value(amxc_ts_t, &trans, "LastContactTime", &now);
    amxd_trans_set_value(cstring_t, &trans, "ExtendedMAC", extaddress);
    amxd_trans_set_value(uint16_t, &trans, "Rloc16", rloci);
    amxd_trans_set_value(cstring_t, &trans, "RoutingRole", ((rloci & 0x1ff) != 0) ? "child" :
                         (leaderrouterid == routerid ? "leader" : "router"));
    amxd_trans_set_value(cstring_t, &trans, "Mode", amxc_string_get(&mode, 0));
    s = amxd_trans_apply(&trans, thread_get_dm());
    amxd_trans_clean(&trans);
    when_failed_trace(s, exit, ERROR, "Transaction node failed [%d]", s);

    dev_setIPAddresses(dev, node);
    dev_setRoutes(dev, node);

    amxc_string_clean(&mode);
exit:
    return;
}


static void handle_topology_response(void* userdata, long httpcode) {
    int ret = 0;
    amxc_var_t var;
    amxc_var_t hvar;

    amxc_var_init(&var);
    amxc_var_init(&hvar);

    struct chunk_t* topo_data = (struct chunk_t*) userdata;
    when_null_trace(topo_data, clean2, ERROR, "No topology found");
    when_null_trace(topo_data->memory, clean2, ERROR, "No topology found");
    when_true_trace(httpcode != HTTP_OK, clean, WARNING, "Topology not available [%ld]", httpcode);

    ret = amxc_var_set(jstring_t, &var, topo_data->memory);
    when_failed_trace(ret, clean, ERROR, "Could not parse retrieved json diagnostics [%d]", ret);
    ret = amxc_var_convert(&hvar, &var, AMXC_VAR_ID_LIST);
    when_failed_trace(ret, clean, ERROR, "Could not convert json to amx list [%d]", ret);

    amxc_var_t devmap;  // keep track of removed nodes
    amxc_var_t linkmap; // keep track of removed links
    amxc_var_init(&devmap);
    amxc_var_init(&linkmap);
    amxc_var_set_type(&devmap, AMXC_VAR_ID_HTABLE);
    amxc_var_set_type(&linkmap, AMXC_VAR_ID_HTABLE);

    amxd_object_t* nodes = amxd_dm_findf(thread_get_dm(), "Thread.MLE.mle1.AssociatedNode");
    amxd_object_for_each(instance, it, nodes) {
        amxd_object_t* node = amxc_container_of(it, amxd_object_t, it);
        const char* key = amxd_object_get_value(cstring_t, node, "ExtendedMAC", NULL);
        amxc_var_add_key(bool, &devmap, key, true);
        free((char*) key);
    }

    // 1st pass on responding devices
    amxc_llist_for_each(it, amxc_var_constcast(amxc_llist_t, &hvar)) {
        amxc_var_t* dev = amxc_var_from_llist_it(it);
        dm_addTopologyNode(dev);

        // remove this device from list of inactive devices
        const char* key = GET_CHAR(dev, "ExtAddress");
        amxc_var_t* el = amxc_var_get_key(&devmap, key, AMXC_VAR_FLAG_DEFAULT);
        if(el != NULL) {
            amxc_var_take_it(el);
            amxc_var_delete(&el);
        } else {
            SAH_TRACE_INFO("Adding new device [%s]", key);
        }
    }

    // 2nd pass on responding devices to handle child links
    amxc_llist_for_each(it, amxc_var_constcast(amxc_llist_t, &hvar)) {
        const amxc_var_t* dev = amxc_var_from_llist_it(it);
        amxd_object_t* node = amxd_object_findf(nodes, "[ExtendedMAC=='%s']", GET_CHAR(dev, "ExtAddress"));
        handle_topology_children(node, GET_ARG(dev, "ChildTable"), dev, &linkmap);
    }

    // 3rd pass to handle router-to-router links
    amxc_llist_for_each(it, amxc_var_constcast(amxc_llist_t, &hvar)) {
        const amxc_var_t* dev = amxc_var_from_llist_it(it);
        handle_topology_routerlinks(dev, &linkmap);
    }

    // remove/mark inactive non-responding devices
    amxc_htable_for_each(it, amxc_var_constcast(amxc_htable_t, &devmap)) {
        const char* key = amxc_htable_it_get_key(it);
        dm_removeInactive(key, nodes);
    }

    // remove all unconfirmed links
    amxd_object_for_each(instance, it, nodes) {
        amxd_object_t* node = amxc_container_of(it, amxd_object_t, it);
        dm_checkLinks(node, &linkmap);
    }

    amxc_var_clean(&devmap);
    amxc_var_clean(&linkmap);

clean:
    free(topo_data->memory);
clean2:
    amxc_var_clean(&var);
    amxc_var_clean(&hvar);
    free(userdata);
}


void send_topology_request(void) {
    struct chunk_t* topo_data = calloc(1, sizeof(struct chunk_t));

    SAH_TRACE_INFO("Sending topology request");
    send_http_request(REST_SERVER REST_DIAGNOSTICS, handle_topology_response, topo_data);
}

