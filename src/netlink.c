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
#include <unistd.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <net/if.h>
#include <linux/if_link.h>


#include <linux/rtnetlink.h>
#include <sys/ioctl.h>

#include <debug/sahtrace.h>
#include <debug/sahtrace_macros.h>

#include "thread.h"
#include "dm.h"
#include "dm_radio.h"
#include "rest.h"
#include "netlink.h"

#define ME "thread"
#define NL_MSG_BUFFER_SIZE 8192
// why is this not found in net/if.h?
#define    IFF_UP 0x1

typedef struct nl_req_s nl_req_t;

struct nl_req_s {
    struct nlmsghdr hdr;
    struct rtgenmsg gen;
};

static int netlink_fd = -1;

static void handle_interface_status(struct ifinfomsg* ifi) {
    amxd_trans_t trans;
    amxd_object_t* radioobj = amxd_dm_findf(thread_get_dm(), "%s", RADIO_PATH);
    amxd_object_t* mleobj = amxd_dm_findf(thread_get_dm(), "%s", MLE_PATH);
    int ifup = ifi->ifi_flags & IFF_UP;

    char* curr_status = amxd_object_get_value(cstring_t, radioobj, "Status", NULL);
    int curr_ifup = (!strcmp(curr_status, "Up") ? 1 : 0);

    SAH_TRACE_INFO("Previous radio Status [%s/%d], new radio status [%s/%d]", curr_status, curr_ifup, (ifup ? "Up" : "Down"), ifup);
    if(curr_ifup != ifup) {
        amxd_trans_init(&trans);
        amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
        amxd_trans_select_object(&trans, radioobj);
        amxd_trans_set_value(cstring_t, &trans, "Status", ifup ? "Up" : "Down");
        amxd_status_t s = amxd_trans_apply(&trans, thread_get_dm());
        if(s != amxd_status_ok) {
            SAH_TRACE_INFO("Transaction error [%d]", s);
        }
        amxd_trans_clean(&trans);
        update_radio_timestamp(radioobj);
        if(!ifup && curr_ifup) {
            amxd_object_t* nodeobj = amxd_dm_findf(thread_get_dm(), "%s", NODE_PATH);
            amxd_trans_init(&trans);
            amxd_trans_set_attr(&trans, amxd_tattr_change_ro, true);
            amxd_trans_select_object(&trans, nodeobj);
            amxd_trans_set_value(bool, &trans, "Connected", false);
            s = amxd_trans_apply(&trans, thread_get_dm());
            if(s != amxd_status_ok) {
                SAH_TRACE_INFO("Transaction error [%d]", s);
            }
            amxd_trans_clean(&trans);
        }

        // This is a workaround in OTBR to force persistency of the radio Enable flag:
        // if OTBR comes up after launch, but radio should have been disabled, then disable it now
        bool radio_enable = amxd_object_get_value(bool, radioobj, "Enable", NULL);
        if(ifup && !radio_enable) {
            change_radio_state(false);
        }
        bool mle_enable = amxd_object_get_value(bool, mleobj, "Enable", NULL);
        if(ifup && radio_enable && mle_enable) {
            send_thread_set_state_request(true);
        }
    }
    free(curr_status);
}

static void build_stats_map(amxc_var_t* statsmap, struct rtnl_link_stats* stats) {
    if(!stats || !statsmap) {
        return;
    }
    amxc_var_add_key(uint64_t, statsmap, "BytesSent", stats->tx_bytes);
    amxc_var_add_key(uint64_t, statsmap, "BytesReceived", stats->rx_bytes);
    amxc_var_add_key(uint64_t, statsmap, "PacketsSent", stats->tx_packets);
    amxc_var_add_key(uint64_t, statsmap, "PacketsReceived", stats->rx_packets);
    amxc_var_add_key(uint64_t, statsmap, "ErrorsSent", stats->tx_errors);
    amxc_var_add_key(uint64_t, statsmap, "ErrorsReceived", stats->rx_errors);
    amxc_var_add_key(uint64_t, statsmap, "DiscardPacketsSent", stats->tx_dropped);
    amxc_var_add_key(uint64_t, statsmap, "DiscardPacketsReceived", stats->rx_dropped);
}

static void rtnl_get_link_stats(struct nlmsghdr* h, amxc_var_t* statsmap) {
    struct ifinfomsg* iface;
    struct rtattr* attribute;
    struct rtnl_link_stats* stats = NULL;
    int len;
    bool found = false;

    iface = NLMSG_DATA(h);
    len = h->nlmsg_len - NLMSG_LENGTH(sizeof(*iface));

    // loop over all attributes for the NEWLINK message
    for(attribute = IFLA_RTA(iface); RTA_OK(attribute, len); attribute = RTA_NEXT(attribute, len)) {
        if(attribute->rta_type == IFLA_IFNAME) {
            if(!strcmp(RTA_DATA(attribute), RADIO_NAME)) {
                found = true;
            }
        } else if((attribute->rta_type == IFLA_STATS)) {
            stats = (struct rtnl_link_stats*) RTA_DATA(attribute);
        }
    }
    if(found) {
        build_stats_map(statsmap, stats);
        if(!statsmap) {
            handle_interface_status(iface);
        }
    }
}

static void netlink_cb(int fd, UNUSED void* priv) {
    char buffer[NL_MSG_BUFFER_SIZE];
    int len = recv(fd, buffer, NL_MSG_BUFFER_SIZE, 0);
    if(len < 0) {
        SAH_TRACE_ERROR("Cannot read netlink message");
        close(fd);
        return;
    }

    for(struct nlmsghdr* nl_msg = (struct nlmsghdr*) buffer; NLMSG_OK(nl_msg, len); nl_msg = NLMSG_NEXT(nl_msg, len)) {
        if((nl_msg->nlmsg_type == RTM_NEWLINK) || (nl_msg->nlmsg_type == RTM_DELLINK) || (nl_msg->nlmsg_type == RTM_GETLINK)) {
            rtnl_get_link_stats(nl_msg, NULL);
        }
    }
}

void retrieve_netlink_stats(amxc_var_t* statsmap) {
    nl_req_t req;              // structure that describes the rtnetlink packet itself
    struct sockaddr_nl kernel; // the remote (kernel space) side of the communication
    struct msghdr rtnl_msg;    // generic msghdr struct for use with sendmsg
    struct iovec io;           // IO vector for sendmsg
    pid_t pid = getpid();
    int msg_done = 0;
    char reply[NL_MSG_BUFFER_SIZE]; /* a large buffer to receive lots of link information */

    when_true_trace(netlink_fd < 0, exit, WARNING, "netlink not yet initialized");

    memset(&rtnl_msg, 0, sizeof(rtnl_msg));
    memset(&kernel, 0, sizeof(kernel));
    memset(&req, 0, sizeof(req));

    kernel.nl_family = AF_NETLINK;

    req.hdr.nlmsg_len = NLMSG_LENGTH(sizeof(struct rtgenmsg));
    req.hdr.nlmsg_type = RTM_GETLINK;
    req.hdr.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    req.hdr.nlmsg_seq = 1;
    req.hdr.nlmsg_pid = pid;
    req.gen.rtgen_family = AF_PACKET; //  no preferred AF, we will get all interfaces

    io.iov_base = &req;
    io.iov_len = req.hdr.nlmsg_len;
    rtnl_msg.msg_iov = &io;
    rtnl_msg.msg_iovlen = 1;
    rtnl_msg.msg_name = &kernel;
    rtnl_msg.msg_namelen = sizeof(kernel);

    SAH_TRACE_INFO("Sending manual netlink msg");

    if(sendmsg(netlink_fd, (struct msghdr*) &rtnl_msg, 0) < 0) {
        SAH_TRACE_ERROR("Error in sendmsg");
    }
    while(!msg_done) {
        int len;
        struct nlmsghdr* msg_ptr;

        struct msghdr rtnl_reply;
        struct iovec io_reply;

        memset(&io_reply, 0, sizeof(io_reply));
        memset(&rtnl_reply, 0, sizeof(rtnl_reply));

        io.iov_base = reply;
        io.iov_len = NL_MSG_BUFFER_SIZE;
        rtnl_reply.msg_iov = &io;
        rtnl_reply.msg_iovlen = 1;
        rtnl_reply.msg_name = &kernel;
        rtnl_reply.msg_namelen = sizeof(kernel);
        if((len = recvmsg(netlink_fd, &rtnl_reply, 0))) {
            for(msg_ptr = (struct nlmsghdr*) reply; NLMSG_OK(msg_ptr, len); msg_ptr = NLMSG_NEXT(msg_ptr, len)) {
                if(msg_ptr->nlmsg_type == NLMSG_DONE) {
                    msg_done = 1;
                } else if(msg_ptr->nlmsg_type == RTM_NEWLINK) {
                    rtnl_get_link_stats(msg_ptr, statsmap);
                }
            }
        }
    }
exit:
    return;
}

int init_netlink_connection(void) {
    struct sockaddr_nl addr;

    netlink_fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
    when_true_trace(netlink_fd < 0, error, ERROR, "Cannot init netlink socket");

    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_pid = getpid();
    addr.nl_groups = RTMGRP_LINK;
    bind(netlink_fd, (struct sockaddr*) &addr, sizeof(addr));

    amxp_connection_add(netlink_fd, netlink_cb, NULL, AMXO_CUSTOM, NULL);

    return 0;
error:
    return -1;
}

void cleanup_netlink_connection(void) {
    amxp_connection_remove(netlink_fd);
    close(netlink_fd);
    netlink_fd = -1;
}
