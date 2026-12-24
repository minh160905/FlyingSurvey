#include "../../src/server/schedule.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>

static void test_waypoint_crud_and_ordering(void)
{
    struct schedule_store store;
    schedule_store_init(&store);

    /* Reject invalid inputs. */
    assert(schedule_add_waypoint(&store, "SIM-01", 0, 21.0, 105.0) == SCHEDULE_INVALID);
    assert(schedule_add_waypoint(&store, "SIM-01", 1, 95.0, 105.0) == SCHEDULE_INVALID);
    assert(schedule_add_waypoint(&store, "SIM-01", 1, 21.0, -181.0) == SCHEDULE_INVALID);

    /* Add out of order; listing must return ascending by position. */
    assert(schedule_add_waypoint(&store, "SIM-01", 3, 21.031, 105.853) == SCHEDULE_OK);
    assert(schedule_add_waypoint(&store, "SIM-01", 1, 21.028, 105.854) == SCHEDULE_OK);
    assert(schedule_add_waypoint(&store, "SIM-01", 2, 21.030, 105.856) == SCHEDULE_OK);
    assert(schedule_add_waypoint(&store, "SIM-01", 2, 21.000, 105.000) == SCHEDULE_DUPLICATE);

    struct schedule_waypoint list[8];
    assert(schedule_list_waypoints(&store, "SIM-01", list, 8) == 3);
    assert(list[0].position == 1 && list[1].position == 2 && list[2].position == 3);

    /* Update existing waypoint and reject missing ones. */
    assert(schedule_update_waypoint(&store, "SIM-01", 2, 21.035, 105.860) == SCHEDULE_OK);
    assert(schedule_update_waypoint(&store, "SIM-01", 9, 21.035, 105.860) == SCHEDULE_NOT_FOUND);
    assert(schedule_list_waypoints(&store, "SIM-01", list, 8) == 3);
    assert(fabs(list[1].latitude - 21.035) < 1e-6);

    /* Delete middle waypoint and confirm remaining order. */
    assert(schedule_delete_waypoint(&store, "SIM-01", 2) == SCHEDULE_OK);
    assert(schedule_delete_waypoint(&store, "SIM-01", 2) == SCHEDULE_NOT_FOUND);
    assert(schedule_list_waypoints(&store, "SIM-01", list, 8) == 2);
    assert(list[0].position == 1 && list[1].position == 3);
}

static void test_demo_route_and_clear(void)
{
    struct schedule_store store;
    schedule_store_init(&store);

    assert(schedule_load_demo_route(&store, "SIM-01") == SCHEDULE_OK);
    struct schedule_waypoint list[8];
    assert(schedule_list_waypoints(&store, "SIM-01", list, 8) == 4);
    assert(list[0].position == 1 && list[3].position == 4);

    schedule_clear_device(&store, "SIM-01");
    assert(schedule_list_waypoints(&store, "SIM-01", list, 8) == 0);
}

int main(void)
{
    test_waypoint_crud_and_ordering();
    test_demo_route_and_clear();
    puts("PASS: server flight schedule and waypoint CRUD");
    return 0;
}
