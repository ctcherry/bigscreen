/*
 * What screens (src/core/screens/) may reach inside the core. Product rules
 * belong in Library Rules (core/library.h), which take the connection from
 * bs_core_library_db; screens never write SQL themselves.
 */
#ifndef BS_CORE_INTERNAL_H
#define BS_CORE_INTERNAL_H

#include <sqlite3.h>

#include "core/core.h"

/* catalog.db with state.db attached as "state". */
sqlite3 *bs_core_library_db(const bs_core *core);
const bs_config *bs_core_config(const bs_core *core);
const bs_ports *bs_core_ports(const bs_core *core);

#endif
