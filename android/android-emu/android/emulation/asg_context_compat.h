// Copyright 2025 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// Local compatibility shim: after the ASG headers moved from
// hardware/google/aemu into hardware/google/gfxstream, the gfxstream
// asg_context header (gfxstream/host/address_space_graphics_types.h) pulls in
// gfxstream/host/ring_buffer.h, which collides with aemu/base/ring_buffer.h
// already used here (both define a global struct ring_buffer). The local QNN
// feature (AddressSpaceQnnRpcContext) needs the ASG ring C types. These
// definitions are byte-identical to the pre-migration aemu ones and are built
// on aemu/base/ring_buffer.h to avoid the duplicate struct ring_buffer.
#pragma once

#include <cstddef>
#include <cstdint>

#include "aemu/base/ring_buffer.h"

#define ASG_COMPAT_PAGE_SIZE 4096

extern "C" {

struct asg_ring_storage {  // directly shared with guest
    char to_host[ASG_COMPAT_PAGE_SIZE];
    char to_host_large_xfer[ASG_COMPAT_PAGE_SIZE];
    char from_host_large_xfer[ASG_COMPAT_PAGE_SIZE];
};

enum asg_host_state {
    ASG_HOST_STATE_NEED_NOTIFY = 0,
    ASG_HOST_STATE_CAN_CONSUME = 1,
    ASG_HOST_STATE_EXIT = 2,
    ASG_HOST_STATE_ERROR = 3,
    ASG_HOST_STATE_RENDERING = 4,
};

struct asg_ring_config {
    uint32_t buffer_size;
    uint32_t flush_interval;
    uint32_t host_consumed_pos;
    uint32_t guest_write_pos;
    uint32_t transfer_mode;
    uint32_t transfer_size;
    uint32_t in_error;
};

struct asg_context {  // ptrs into RingStorage
    struct ring_buffer* to_host;
    char* buffer;
    asg_host_state* host_state;
    asg_ring_config* ring_config;
    struct ring_buffer_with_view to_host_large_xfer;
    struct ring_buffer_with_view from_host_large_xfer;
};

inline struct asg_context asg_context_create(
    char* ring_storage, char* buffer, uint32_t buffer_size) {
    struct asg_context res;
    res.to_host = reinterpret_cast<struct ring_buffer*>(
        ring_storage + offsetof(struct asg_ring_storage, to_host));
    res.to_host_large_xfer.ring = reinterpret_cast<struct ring_buffer*>(
        ring_storage + offsetof(struct asg_ring_storage, to_host_large_xfer));
    res.from_host_large_xfer.ring = reinterpret_cast<struct ring_buffer*>(
        ring_storage + offsetof(struct asg_ring_storage, from_host_large_xfer));
    ring_buffer_init(res.to_host);
    res.buffer = buffer;
    res.host_state = reinterpret_cast<asg_host_state*>(&res.to_host->state);
    res.ring_config = reinterpret_cast<asg_ring_config*>(res.to_host->config);
    ring_buffer_view_init(res.to_host_large_xfer.ring,
                          &res.to_host_large_xfer.view,
                          (uint8_t*)res.buffer, buffer_size);
    ring_buffer_view_init(res.from_host_large_xfer.ring,
                          &res.from_host_large_xfer.view,
                          (uint8_t*)res.buffer, buffer_size);
    return res;
}

}  // extern "C"
