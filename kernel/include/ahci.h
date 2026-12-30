#pragma once
#include <stdint.h>

/* AHCI (SATA) block driver using polled command lists over MMIO. */
void ahci_probe(void);
