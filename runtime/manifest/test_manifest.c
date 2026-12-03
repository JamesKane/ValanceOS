// SPDX-License-Identifier: BSD-2-Clause
// Host tests for manifest_validate: a manifest that lies must be refused, and
// refusing it must not read outside its tables.
#include "manifest.h"
#include <stdio.h>
#include <stdlib.h>

static int g_fails;

#define CHECK(cond, what) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, what); \
            ++g_fails; \
        } \
    } while (0)

// The tables are on the heap at their exact size, so a sanitizer sees any overrun.
static ManBad validate(const ManSupply *last) {
    static const ManDomain DOMS[1] = { { "root", MAN_NONE, 0, nullptr } };
    static const uint16_t NEXT[1] = { 1 };
    ManSupply *sup = malloc(2 * sizeof(*sup));
    ManInstance *inst = malloc(sizeof(*inst));
    if (!sup || !inst) exit(2);
    sup[0] = (ManSupply){ .name = "a", .kind = MAN_KIND_POWER, .by = 0, .under = NEXT, .under_len = 1 };
    sup[1] = *last;
    inst[0] = (ManInstance){ .name = "i", .domain = MAN_NONE, .via = MAN_NONE };
    Manifest m = { .chip = "x", .domains = DOMS, .domains_len = 1, .supplies = sup, .supplies_len = 2, .instances = inst, .instances_len = 1 };
    ManBad b = manifest_validate(&m);
    free(sup);
    free(inst);
    return b;
}

int main(void) {
    static const uint16_t FAR_SUPPLY[1] = { 99 };
    static const uint16_t FAR_INSTANCE[1] = { 500 };

    // The first supply is sound and sits under the second, whose own links dangle.
    // The depth walk from the first must not follow them.
    ManSupply under = { .name = "b", .kind = MAN_KIND_POWER, .by = 0, .under = FAR_SUPPLY, .under_len = 1 };
    CHECK(validate(&under).kind == MAN_BAD_DANGLING, "a later supply under one that isn't there");
    ManSupply through = { .name = "b", .kind = MAN_KIND_POWER, .by = 0, .through = FAR_INSTANCE, .through_len = 1 };
    CHECK(validate(&through).kind == MAN_BAD_DANGLING, "a later supply through an instance that isn't there");
    ManSupply sound = { .name = "b", .kind = MAN_KIND_POWER, .by = MAN_NONE };
    CHECK(validate(&sound).kind == MAN_OK, "the control: a sound manifest passes");

    if (g_fails) return 1;
    printf("manifest: all tests passed\n");
    return 0;
}
