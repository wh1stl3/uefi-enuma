/* SPDX-License-Identifier: MIT */
#ifndef ENUMA_SMMU_4K_IO_LIB_H
#define ENUMA_SMMU_4K_IO_LIB_H

#include "ArmSmmu4KMmio.h"

/*
 * The caller supplies and retains a live Device mapping, its exact length,
 * the mapping descriptor and the output for the entire I/O lifetime. Inputs
 * and output must be disjoint. This function neither maps nor accesses it.
 * ArmSmmu4KBindMmio supplies the accessors and their boundary semantics.
 *
 * Dependency: UniXNU kits/ArmSmmu4K, commit
 * 693f5d9cae8a408dd18b39f3f9fdc4228c934241, MIT.
 */
ArmSmmu4KStatus EnumaSmmu4KBindIo(ArmSmmu4KMmio *mapping, ArmSmmu4KIo *out);

#endif
