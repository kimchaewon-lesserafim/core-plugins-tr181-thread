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
#include <sys/inotify.h>

#include <debug/sahtrace.h>
#include <debug/sahtrace_macros.h>

#include "thread.h"
#include "dm.h"
#include "rest.h"
#include "inotify.h"

#define THREAD_DIR "/var/lib/thread"

#define MAX_EVENTS 1024                                     /* Max. number of events to process at one go */
#define LEN_NAME 256                                        /* Assuming length of the filename won't exceed 8 bytes */
#define EVENT_SIZE ( sizeof(struct inotify_event))          /* Size of one event */
#define BUF_LEN ( MAX_EVENTS * ( EVENT_SIZE + LEN_NAME ))   /* Buffer to store the data of events */

#define ME "thread"

static int inotify_fd = -1;
static int inotify_wd = -1;

static void inotify_cb(int fd, UNUSED void* priv) {
    char buffer[BUF_LEN] = {};
    int len = 0;
    int i = 0;

    SAH_TRACE_INFO("Received new inotify event");
    len = read(fd, buffer, BUF_LEN - 1);
    when_true_trace(len < 0, exit, ERROR, "Cannot read inotify socket");

    while(i < len) {
        struct inotify_event* event = (struct inotify_event*) &buffer[i];
        if(event->mask & IN_MODIFY) {
            SAH_TRACE_INFO("Thread settings being modified, waiting for close...");
        }
        if(event->mask & IN_CLOSE_WRITE) {
            SAH_TRACE_INFO("Thread settings modified");

            // trigger thread sync()
            send_dataset_request();
            send_nodeinfo_request();
            send_coprocessorinfo_request();
        }
        i += EVENT_SIZE + event->len;
    }

exit:
    return;
}

int init_inotify(void) {
    struct stat st = {0};

    inotify_fd = inotify_init();
    when_true_trace(inotify_fd < 0, error, ERROR, "Cannot init inotify");

    if(stat(THREAD_DIR, &st) == -1) {
        SAH_TRACE_INFO("Thread inotify dir does not exist yet");
        when_failed_trace(mkdir(THREAD_DIR, 0700), error, ERROR, "Could not create thread directory and set up inotify");
    }

    inotify_wd = inotify_add_watch(inotify_fd, THREAD_DIR, IN_MODIFY | IN_CLOSE_WRITE);
    when_true_trace(inotify_wd < 0, error, ERROR, "Cannot init inotify");

    amxo_connection_add(thread_get_parser(), inotify_fd, inotify_cb, NULL, AMXO_CUSTOM, NULL);

    return 0;
error:
    return -1;
}

void clean_inotify(void) {
    inotify_rm_watch(inotify_fd, inotify_wd);
    close(inotify_fd);
}
