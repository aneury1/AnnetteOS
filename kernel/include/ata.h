#pragma once
#include <stdint.h>

/* Legacy IDE / ATA PIO probes; publishes disks through block_register(). */
void ata_probe(void);
