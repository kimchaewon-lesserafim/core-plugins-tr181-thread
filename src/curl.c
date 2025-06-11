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

#include "thread.h"
#include "curl.h"

#define ME "thread"

static CURLM* multi = NULL;
static amxp_timer_t* multi_timer = NULL;

#define my_curl_easy_setopt(A, B, C)                     \
    res = curl_easy_setopt((A), (B), (C));               \
    if(res != CURLE_OK) {                                \
        SAH_TRACE_ERROR("Setopt(%s, %s) failed: %d",     \
                        #B, #C, res);                    \
        goto exit;                                       \
    }

struct httpreq_cb_t;
typedef struct httpreq_cb_t {
    CURL* handle;
    httpreq_cb_fn_t fn;
    void* userdata;
    struct curl_slist* headers;
    struct httpreq_cb_t* next;
} httpreq_cb_t;

static httpreq_cb_t* httpreq_cb_map = NULL;

static void httpreq_cb_add(CURL* handle, httpreq_cb_fn_t func, void* userdata, struct curl_slist* headers) {
    httpreq_cb_t* root = httpreq_cb_map;
    httpreq_cb_t* map = calloc(1, sizeof(httpreq_cb_t));
    map->handle = handle;
    map->fn = func;
    map->userdata = userdata;
    map->headers = headers;
    map->next = root;
    httpreq_cb_map = map;
}

static void httpreq_cb_destroy(httpreq_cb_t* map) {
    httpreq_cb_t* cur = httpreq_cb_map;
    httpreq_cb_t* prev = NULL;
    while(cur) {
        if(cur == map) {
            if(prev) {
                prev->next = cur->next;
            } else {
                httpreq_cb_map = cur->next;
            }
            break;
        }
        prev = cur;
        cur = cur->next;
    }
    free(map);
}

static httpreq_cb_t* httpreq_cb_find(CURL* handle) {
    httpreq_cb_t* m = httpreq_cb_map;
    while(m) {
        if(m->handle == handle) {
            return m;
        }
        m = m->next;
    }
    SAH_TRACE_INFO("Cannot find callback for this handle");
    return NULL;
}

static void httpreq_cb_finish(CURL* handle, long httpcode) {
    httpreq_cb_t* map = httpreq_cb_find(handle);
    if(map) {
        if(map->fn) {
            map->fn(map->userdata, httpcode);
        }
        if(map->headers) {
            curl_slist_free_all(map->headers);
        }
        httpreq_cb_destroy(map);
    }
    curl_easy_cleanup(handle);
}

static size_t handle_partial_data(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t realsize = size * nmemb;
    struct chunk_t* mem = (struct chunk_t*) userp;
    SAH_TRACE_INFO("Handle partial data [%p %zu %zu %p %p %zu]", contents, size, nmemb, userp, mem->memory, mem->size);

    mem->memory = (char*) realloc(mem->memory, mem->size + realsize + 1);
    when_null_trace(mem->memory, error, ERROR, "Out of memory");

    memcpy(&(mem->memory[mem->size]), contents, realsize);
    mem->size += realsize;
    mem->memory[mem->size] = 0;

    return realsize;
error:
    return 0;
}

void send_http_put_request(const char* url, const char* putdata, httpreq_cb_fn_t func, struct chunk_t* chunk, void* userdata) {
    CURLcode res;
    CURL* handle = NULL;

    when_null_trace(userdata, exit, WARNING, "Aborting PUT command: no userdata supplied");
    when_null_trace(putdata, exit, WARNING, "Aborting PUT command: no data supplied");
    when_null_trace(chunk, exit, WARNING, "Aborting PUT command: no chunk memory supplied");
    handle = curl_easy_init();

    if(chunk->memory != NULL) {
        free(chunk->memory);
        chunk->memory = NULL;
    }

    chunk->memory = (char*) malloc(1);
    memset(chunk->memory, 0, 1);
    chunk->size = 0;

    struct curl_slist* headers = NULL;
    headers = curl_slist_append(headers, "Content-Type: text/plain");

    my_curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE, (long) strlen(putdata));
    my_curl_easy_setopt(handle, CURLOPT_COPYPOSTFIELDS, putdata);
    my_curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
    my_curl_easy_setopt(handle, CURLOPT_CUSTOMREQUEST, "PUT");
    my_curl_easy_setopt(handle, CURLOPT_URL, url);
    my_curl_easy_setopt(handle, CURLOPT_WRITEDATA, (void*) chunk);
    my_curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, handle_partial_data);

    httpreq_cb_add(handle, func, userdata, headers);

    curl_multi_add_handle(multi, handle);
    SAH_TRACE_INFO("Sending http PUT request [%s]", url);

exit:
    return;
}

void send_http_put_json_request(const char* url, const char* putdata, httpreq_cb_fn_t func, void* userdata) {
    CURLcode res;
    CURL* handle = NULL;

    when_null_trace(putdata, exit, WARNING, "Aborting PUT command: no data supplied");
    handle = curl_easy_init();

    my_curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE, (long) strlen(putdata));
    my_curl_easy_setopt(handle, CURLOPT_COPYPOSTFIELDS, putdata);
    my_curl_easy_setopt(handle, CURLOPT_CUSTOMREQUEST, "PUT");
    my_curl_easy_setopt(handle, CURLOPT_URL, url);

    httpreq_cb_add(handle, func, userdata, NULL);

    curl_multi_add_handle(multi, handle);
    SAH_TRACE_INFO("Sending http PUT request [%s]", url);

exit:
    return;
}

void send_http_request_with_header(const char* url, httpreq_cb_fn_t func, const char* header, struct chunk_t* chunk, void* userdata) {
    CURLcode res;
    CURL* handle = curl_easy_init();
    struct curl_slist* headers = NULL;

    if(chunk->memory != NULL) {
        free(chunk->memory);
        chunk->memory = NULL;
    }

    chunk->memory = (char*) malloc(1);
    memset(chunk->memory, 0, 1);
    chunk->size = 0;

    if(header) {
        headers = curl_slist_append(headers, header);
        curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
    }
    my_curl_easy_setopt(handle, CURLOPT_WRITEDATA, (void*) chunk);
    my_curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, handle_partial_data);
    curl_easy_setopt(handle, CURLOPT_URL, url);

    httpreq_cb_add(handle, func, userdata, headers);

    curl_multi_add_handle(multi, handle);
    SAH_TRACE_INFO("Sending http request [%s]", url);

exit:
    return;
}

void send_http_request(const char* url, httpreq_cb_fn_t func, struct chunk_t* userdata) {
    send_http_request_with_header(url, func, NULL, userdata, userdata);
}

static void socket_handle_message(int fd, UNUSED void* priv) {
    int running = 0;
    int flags = 0;
    CURLMsg* message = NULL;
    flags |= CURL_CSELECT_IN;

    curl_multi_socket_action(multi, fd, flags, &running);

    while((message = curl_multi_info_read(multi, &running))) {
        switch(message->msg) {
        case CURLMSG_DONE: {
            long http_code = 0;
            curl_easy_getinfo(message->easy_handle, CURLINFO_RESPONSE_CODE, &http_code);
            if(http_code == HTTP_OK) {
                SAH_TRACE_INFO("Returned 200 OK");
            } else if(http_code == HTTP_NO_CONTENT) {
                SAH_TRACE_INFO("Returned 204 No content");
            } else {
                SAH_TRACE_ERROR("HTTP request failed (error %ld)", http_code);
            }
            curl_multi_remove_handle(multi, message->easy_handle);
            httpreq_cb_finish(message->easy_handle, http_code);
        }
        break;
        default: {
            SAH_TRACE_INFO("Got message [%d]", message->msg);
        }
        break;
        }
    }
}

static int sock_cb(UNUSED CURL* e, curl_socket_t s, int what, UNUSED void* ctx, UNUSED void* sockp) {
    const char* whatstr[] = { "none", "IN", "OUT", "INOUT", "REMOVE" };

    SAH_TRACE_INFO("Socket callback [%s]", whatstr[what]);

    if(what == CURL_POLL_REMOVE) {
        SAH_TRACE_INFO("Removing socket from event loop");
        amxo_connection_remove(thread_get_parser(), s);
        //curl_multi_assign(multi, s, NULL);
    } else {
        SAH_TRACE_INFO("Adding socket [%d] to event loop", s);
        amxo_connection_add(thread_get_parser(), s, socket_handle_message, NULL, AMXO_CUSTOM, NULL);
        //curl_multi_assign(multi, s, sockp);
    }
    return 0;
}

static int multi_timer_cb(UNUSED CURLM* m, long timeout_ms, UNUSED void* ctx) {
    SAH_TRACE_INFO("Start multi timeout [%ld ms]", timeout_ms);

    if(timeout_ms == -1) {
        // stop timer
        amxp_timer_stop(multi_timer);
    } else {
        // start timer
        amxp_timer_start(multi_timer, timeout_ms);
    }

    return 0;
}

static void multi_timer_handler(UNUSED amxp_timer_t* timer, UNUSED void* priv) {
    int running;
    SAH_TRACE_INFO("Multi timeout expired");
    curl_multi_socket_action(multi, CURL_SOCKET_TIMEOUT, 0, &running);
}

int init_webservice_connection(void) {
    CURLcode res = curl_global_init(CURL_GLOBAL_ALL);
    when_true_trace(res != CURLE_OK, error, ERROR, "Cannot init curl");

    multi = curl_multi_init();

    amxp_timer_new(&multi_timer, multi_timer_handler, multi);
    amxp_timer_start(multi_timer, 0);

    curl_multi_setopt(multi, CURLMOPT_SOCKETFUNCTION, sock_cb);
    curl_multi_setopt(multi, CURLMOPT_TIMERFUNCTION, multi_timer_cb);
    curl_multi_setopt(multi, CURLMOPT_PIPELINING, CURLPIPE_HTTP1 | CURLPIPE_MULTIPLEX);

    return 0;
error:
    return -1;
}

