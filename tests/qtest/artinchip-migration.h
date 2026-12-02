/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARTINCHIP_MIGRATION_H
#define ARTINCHIP_MIGRATION_H

#include "libqtest.h"

void artinchip_migrate(QTestState *source, QTestState *target);
void artinchip_migrate_expect_rejection(QTestState *source, QTestState *target);

#endif
