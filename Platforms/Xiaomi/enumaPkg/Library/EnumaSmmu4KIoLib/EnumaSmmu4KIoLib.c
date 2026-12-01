/* SPDX-License-Identifier: MIT */
#include "EnumaSmmu4KIoLib.h"

ArmSmmu4KStatus
EnumaSmmu4KBindIo(ArmSmmu4KMmio *mapping, ArmSmmu4KIo *out)
{
    return ArmSmmu4KBindMmio(mapping, out);
}
