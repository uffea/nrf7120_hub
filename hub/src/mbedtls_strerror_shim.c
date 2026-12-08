/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/*
 * The Matter mbedTLS X.509 code (CHIP_CRYPTO_USE_X509, needed for device
 * attestation on the commissioner) logs errors with mbedtls_strerror() because
 * the mbedTLS configuration it is compiled against defines MBEDTLS_ERROR_C.
 * The mbedTLS library in this image is built without it, so provide a minimal
 * (weak) fallback that prints the numeric error code.
 */

#include <stddef.h>
#include <stdio.h>
#include <zephyr/toolchain.h>

__weak void mbedtls_strerror(int errnum, char *buffer, size_t buflen)
{
	if (buffer == NULL || buflen == 0) {
		return;
	}

	snprintf(buffer, buflen, "-0x%04X", (unsigned int)(errnum < 0 ? -errnum : errnum));
}
