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
#ifndef _DM_H
#define _DM_H

typedef struct deferred_userdata_t {
    bool deferred;
    uint64_t deferid;
} deferred_userdata_t;

// helper functions:

amxd_status_t create_dm_instance(const char* path, const char* key);
amxd_status_t set_dm_param(const char* path, const char* name, const char* value);
amxd_status_t set_dm_param_bool(const char* path, const char* name, bool value);
void set_prefixed_bool_param(const char* path, const char* param, bool value);

#define DEFINE_GET_PREFIXED_SIG(type) \
    type get_prefixed_ ## type(amxd_object_t * object, const char* param);

#define get_prefixed_value(type, object, name) \
    get_prefixed_ ## type(object, name)

// Generate helpers functions for reading types: cstring_t, bool, uint32_t
DEFINE_GET_PREFIXED_SIG(cstring_t)
DEFINE_GET_PREFIXED_SIG(bool)
DEFINE_GET_PREFIXED_SIG(uint32_t)

// Functions mapping to TR181 DM functions:

void _BorderRouter_set_otbr_state(UNUSED const char* const sig_name,
                                  const amxc_var_t* const data,
                                  UNUSED void* const priv);

amxd_status_t _MLE_getActiveDataset(UNUSED amxd_object_t* obj,
                                    UNUSED amxd_function_t* func,
                                    UNUSED amxc_var_t* args,
                                    amxc_var_t* ret);
amxd_status_t _MLE_getPendingDataset(UNUSED amxd_object_t* obj,
                                     UNUSED amxd_function_t* func,
                                     UNUSED amxc_var_t* args,
                                     amxc_var_t* ret);
amxd_status_t _MLE_setActiveDataset(UNUSED amxd_object_t* obj,
                                    UNUSED amxd_function_t* func,
                                    amxc_var_t* args,
                                    amxc_var_t* ret);
amxd_status_t _MLE_setPendingDataset(UNUSED amxd_object_t* obj,
                                     UNUSED amxd_function_t* func,
                                     amxc_var_t* args,
                                     amxc_var_t* ret);

void _MLE_set_state(const char* const sig_name,
                    const amxc_var_t* const data,
                    void* const priv);

amxd_status_t _Thread_PollTopology(amxd_object_t* obj,
                                   amxd_function_t* func,
                                   amxc_var_t* args,
                                   amxc_var_t* ret);
#endif
