/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARTINCHIP_MIGRATION_H
#define ARTINCHIP_MIGRATION_H

#include "libqtest.h"

void artinchip_migrate(QTestState *source, QTestState *target);

#endif
