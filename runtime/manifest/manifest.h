// SPDX-License-Identifier: BSD-2-Clause
// What the kernel builds at boot: domains, supplies, instances, endpoints, and grants.
// Freestanding C23: depends only on <stddef.h> and <stdint.h>.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr size_t MAN_MAX_DEPTH = 8;
static constexpr size_t MAN_MAX_DOMAINS = 64;
static constexpr uint16_t MAN_NONE = UINT16_MAX;

typedef struct {
    const char *name;
    uint16_t parent; // MAN_NONE for root
    uint32_t budget;
    const char *image; // nullptr if none
} ManDomain;

enum ManKind : uint8_t {
    MAN_KIND_POWER = 0,
    MAN_KIND_CLOCK = 1,
    MAN_KIND_RESET = 2,
};

typedef struct {
    const char *name;
    enum ManKind kind;
    uint16_t by; // MAN_NONE for root
    const uint16_t *under;
    size_t under_len;
    const uint16_t *through;
    size_t through_len;
} ManSupply;

typedef struct {
    const char *name;
    uint16_t domain; // MAN_NONE for kernel
    uint64_t base;
    uint64_t size;
    const uint16_t *needs;
    size_t needs_len;
    const uint32_t *lines;
    size_t lines_len;
    const uint32_t *streams;
    size_t streams_len;
    uint16_t via; // MAN_NONE if none
    bool translator;
    bool confined;
} ManInstance;

enum ManWhatKind : uint8_t {
    MAN_WHAT_OWN = 0,
    MAN_WHAT_PORT,
    MAN_WHAT_MEMORY,
    MAN_WHAT_BUFFER,
    MAN_WHAT_RING,
    MAN_WHAT_CLIENT,
    MAN_WHAT_SERVER,
    MAN_WHAT_TRAP,
    MAN_WHAT_WINDOW,
    MAN_WHAT_RECEIVED,
    MAN_WHAT_CHILD,
};

typedef struct {
    enum ManWhatKind kind;
    union {
        struct {
            bool spawn;
        } own;
        uint16_t port;
        struct {
            uint64_t words;
        } memory;
        struct {
            uint64_t words;
            uint64_t va;
        } buffer;
        struct {
            uint64_t entries;
            uint64_t va;
        } ring;
        uint16_t client;
        uint16_t server;
        struct {
            uint32_t function;
        } trap;
        struct {
            uint64_t va;
        } window;
        uint16_t received;
        uint16_t child;
    };
} ManWhat;

typedef struct {
    uint16_t domain;
    uint32_t slot;
    ManWhat what;
} ManGrant;

typedef struct {
    const char *name;
    uint64_t protocol;
} ManEndpoint;

typedef struct {
    const char *chip;
    const ManDomain *domains;
    size_t domains_len;
    const ManSupply *supplies;
    size_t supplies_len;
    const ManInstance *instances;
    size_t instances_len;
    const ManEndpoint *endpoints;
    size_t endpoints_len;
    const ManGrant *grants;
    size_t grants_len;
} Manifest;

enum ManBadKind : uint32_t {
    MAN_OK = 0,
    MAN_BAD_NO_ROOT,
    MAN_BAD_TWO_ROOTS,
    MAN_BAD_PARENT_AFTER_CHILD,
    MAN_BAD_TOO_DEEP,
    MAN_BAD_DANGLING,
    MAN_BAD_BUDGET_UNUSABLE,
    MAN_BAD_PARENT_CANT_SPAWN,
    MAN_BAD_CHILD_MISPLACED,
    MAN_BAD_SLOT_TWICE,
    MAN_BAD_PORT_IN_WRONG_DOMAIN,
    MAN_BAD_WINDOWS_MEET,
    MAN_BAD_LINE_TWICE,
    MAN_BAD_STREAM_TWICE,
    MAN_BAD_CONFINED_WRONG,
    MAN_BAD_SUPPLY_CYCLE,
    MAN_BAD_SUPPLY_NO_ROOT,
    MAN_BAD_NO_SERVER,
    MAN_BAD_TWO_SERVERS,
    MAN_BAD_NO_CLIENT,
    MAN_BAD_CALLS_ITSELF,
    MAN_BAD_CALL_CYCLE,
    MAN_BAD_TRAP,
    MAN_BAD_TOO_MANY_DOMAINS,
};

typedef struct {
    enum ManBadKind kind;
    const char *tag;
    size_t index;
    size_t other;
    uint32_t id;
} ManBad;

ManBad manifest_validate(const Manifest *m);
uint64_t manifest_total_budget(const Manifest *m);
