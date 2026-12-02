/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "artinchip-migration.h"
#include "qobject/qdict.h"

static void wait_for_transfer(QTestState *qts, const char *endpoint,
                              const char *expected, int64_t deadline)
{
    for (;;) {
        g_autoptr(QDict) reply = qtest_qmp_assert_success_ref(
            qts, "{'execute':'query-migrate'}");
        const char *status = qdict_get_try_str(reply, "status");

        if (g_strcmp0(status, expected) == 0) {
            return;
        }
        if (g_strcmp0(status, "completed") == 0 ||
            g_strcmp0(status, "failed") == 0 ||
            g_strcmp0(status, "cancelled") == 0 ||
            g_get_monotonic_time() >= deadline) {
            g_error("%s migration status %s: %s", endpoint, status ?: "unset",
                    qdict_get_try_str(reply, "error-desc") ?: "no error");
        }
        g_usleep(10000);
    }
}

static void transfer(QTestState *source, QTestState *target, bool success)
{
    g_autofree char *directory = g_dir_make_tmp("aic-migrate-XXXXXX", NULL);
    g_autofree char *path = NULL;
    g_autofree char *uri = NULL;
    int64_t deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;

    g_assert_nonnull(directory);
    path = g_build_filename(directory, "migration", NULL);
    uri = g_strdup_printf("unix:%s", path);
    qtest_qmp_assert_success(target, "{'execute':'migrate-incoming',"
                             "'arguments':{'uri':%s,'exit-on-error':false}}",
                             uri);
    qtest_qmp_assert_success(source, "{'execute':'migrate',"
                             "'arguments':{'uri':%s}}", uri);
    wait_for_transfer(target, "destination", success ? "completed" : "failed",
                      deadline);
    if (success) {
        wait_for_transfer(source, "source", "completed", deadline);
    }
    unlink(path);
    g_assert_cmpint(rmdir(directory), ==, 0);
}

void artinchip_migrate(QTestState *source, QTestState *target)
{
    transfer(source, target, true);
}

void artinchip_migrate_expect_rejection(QTestState *source, QTestState *target)
{
    transfer(source, target, false);
}
