// One compile unit of an e2e target's functions (tools/cpu_e2e.py --shards).
#pragma once

#include "cpu_e2e_steps.h"
#ifdef ANY360_CPU_TEST_REX
#include "cpu_bridge.h"
#endif
#if defined(ANY360_CPU_E2E_BIND) || defined(ANY360_CPU_E2E_SHARD_BIND)
#ifdef ANY360_CPU_E2E_SHARD_PLAIN
#include "cpu_e2e_bind_plain_table.h"
#endif
#include "cpu_e2e_bind_table.h"
#else
#ifdef ANY360_CPU_E2E_SHARD_PLAIN
#include "cpu_e2e_plain_table.h"
#endif
#include "cpu_e2e_table.h"
#endif
