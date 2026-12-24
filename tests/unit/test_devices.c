#include "../../src/server/devices.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_device_crud_and_ownership(void)
{
    struct device_registry reg;
    device_registry_init(&reg);

    assert(device_add(&reg, 1, "SIM-01", "Hanoi Survey Drone 1") == DEVICE_OK);
    assert(device_add(&reg, 1, "SIM-01", "Duplicate") == DEVICE_DUPLICATE);
    assert(device_add(&reg, 1, "bad id!", "Invalid") == DEVICE_INVALID);
    assert(device_add(&reg, 1, "SIM-02", "Hanoi Survey Drone 2") == DEVICE_OK);
    assert(device_add(&reg, 2, "SIM-03", "Other User Drone") == DEVICE_OK);

    /* List only devices belonging to owner 1. */
    struct device_record list[8];
    assert(device_list_for_owner(&reg, 1, list, 8) == 2);
    assert(device_list_for_owner(&reg, 2, list, 8) == 1);

    /* Get & update enforced by owner_id. */
    struct device_record rec;
    assert(device_get(&reg, 2, "SIM-01", &rec) == DEVICE_FORBIDDEN);
    assert(device_get(&reg, 1, "SIM-01", &rec) == DEVICE_OK);
    assert(strcmp(rec.name, "Hanoi Survey Drone 1") == 0);

    assert(device_update(&reg, 2, "SIM-01", "Hacked") == DEVICE_FORBIDDEN);
    assert(device_update(&reg, 1, "SIM-01", "Updated Drone 1") == DEVICE_OK);
    assert(device_get(&reg, 1, "SIM-01", &rec) == DEVICE_OK);
    assert(strcmp(rec.name, "Updated Drone 1") == 0);

    /* Delete enforced by owner_id. */
    assert(device_delete(&reg, 2, "SIM-02") == DEVICE_FORBIDDEN);
    assert(device_delete(&reg, 1, "SIM-02") == DEVICE_OK);
    assert(device_get(&reg, 1, "SIM-02", &rec) == DEVICE_NOT_FOUND);
    assert(device_list_for_owner(&reg, 1, list, 8) == 1);
}

static void test_online_controls_and_telemetry(void)
{
    struct device_registry reg;
    device_registry_init(&reg);
    assert(device_add(&reg, 10, "SIM-01", "Surveyor") == DEVICE_OK);

    /* Offline device rejects power and control commands. */
    assert(device_set_power(&reg, 10, "SIM-01", true) == DEVICE_OFFLINE);
    assert(device_set_controls(&reg, 10, "SIM-01", 12.0, 90.0) == DEVICE_OFFLINE);

    /* Attach socket -> online -> commands succeed for owner, forbidden for others. */
    assert(device_attach_fd(&reg, "SIM-01", 15) == DEVICE_OK);
    assert(device_find_by_fd(&reg, 15) != NULL);
    assert(device_set_power(&reg, 99, "SIM-01", true) == DEVICE_FORBIDDEN);
    assert(device_set_power(&reg, 10, "SIM-01", true) == DEVICE_OK);
    assert(device_set_controls(&reg, 10, "SIM-01", 18.5, 110.0) == DEVICE_OK);
    assert(device_set_controls(&reg, 10, "SIM-01", 50.0, 110.0) == DEVICE_INVALID);

    struct proto_telemetry report = {
        .device_id = "SIM-01",
        .measured_at = 1765000000LL,
        .latitude = 21.0285,
        .longitude = 105.8542,
        .altitude_m = 110.0,
        .speed_m_s = 18.5,
        .temperature_c = 27.5,
        .humidity_pct = 62.0,
        .air_quality_index = 38,
        .operating_state = "FLYING",
        .battery_pct = 91.0,
        .remaining_range_m = 4550.0
    };
    assert(device_record_telemetry(&reg, &report) == DEVICE_OK);

    struct device_record out;
    assert(device_get(&reg, 10, "SIM-01", &out) == DEVICE_OK);
    assert(out.has_telemetry && out.last_telemetry.air_quality_index == 38);

    char detached[PROTO_DEVICE_ID_MAX];
    assert(device_detach_fd(&reg, 15, detached, sizeof(detached)));
    assert(strcmp(detached, "SIM-01") == 0);
    assert(device_set_power(&reg, 10, "SIM-01", false) == DEVICE_OFFLINE);
}

int main(void)
{
    test_device_crud_and_ownership();
    test_online_controls_and_telemetry();
    puts("PASS: server device CRUD, ownership, online state, and telemetry");
    return 0;
}
