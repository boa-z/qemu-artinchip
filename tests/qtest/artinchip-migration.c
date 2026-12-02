/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "artinchip-migration.h"
#include "qobject/qdict.h"

static void wait_for_transfer(QTestState *qts, const char *endpoint,
                              int64_t deadline)
{
    for (;;) {
        g_autoptr(QDict) reply = qtest_qmp_assert_success_ref(
            qts, "{'execute':'query-migrate'}");
        const char *status = qdict_get_try_str(reply, "status");

        if (g_strcmp0(status, "completed") == 0) {
            return;
        }
        if (g_strcmp0(status, "failed") == 0 ||
            g_strcmp0(status, "cancelled") == 0 ||
            g_get_monotonic_time() >= deadline) {
            g_error("%s migration status %s: %s", endpoint, status ?: "unset",
                    qdict_get_try_str(reply, "error-desc") ?: "no error reported");
        }
        g_usleep(10000);
    }
}

void artinchip_migrate(QTestState *source, QTestState *target)
{
    g_autofree char *directory = g_dir_make_tmp("aic-migrate-XXXXXX", NULL);
    g_autofree char *path = NULL;
    g_autofree char *uri = NULL;
    int64_t deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;

    g_assert_nonnull(directory);
    path = g_build_filename(directory, "migration", NULL);
    uri = g_strdup_printf("unix:%s", path);
    qtest_qmp_assert_success(target, "{'execute':'migrate-incoming',"
                             "'arguments':{'uri':%s,'exit-on-error':false}}", uri);
    qtest_qmp_assert_success(source, "{'execute':'migrate',"
                             "'arguments':{'uri':%s}}", uri);
    wait_for_transfer(target, "destination", deadline);
    wait_for_transfer(source, "source", deadline);
    unlink(path);
    g_assert_cmpint(rmdir(directory), ==, 0);
}
