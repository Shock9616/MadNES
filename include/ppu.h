#ifndef PPU_H
#define PPU_H

#include "types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The PPU renders a 256x240 pixel picture, one frame at a time
#define PPU_FRAME_WIDTH  (256)
#define PPU_FRAME_HEIGHT (240)

// Nametable mirroring modes, as read from bit 0 (and bit 3) of the iNES
// header's Flags 6 byte
typedef enum {
    MIRROR_HORIZONTAL = 0,
    MIRROR_VERTICAL = 1,
    MIRROR_FOUR_SCREEN = 2,
} MirrorMode;

/**
 * Allocate the PPU's framebuffer and put it into its post-reset power-up
 * state.
 *
 * @param ppu - The PPU to initialize
 * @param chr_rom - Pointer to the cartridge's CHR-ROM data (pattern tables).
 *                  Pass NULL (and chr_rom_size 0) for cartridges that use
 *                  CHR-RAM instead; the PPU will use its own internal RAM in
 *                  that case.
 * @param chr_rom_size - The size of chr_rom in bytes (0 if CHR-RAM is used)
 * @param mirroring - The nametable mirroring mode for this cartridge
 */
void ppuInit(PPU* ppu, const uint8_t* chr_rom, size_t chr_rom_size, MirrorMode mirroring);

/**
 * Free any memory owned by the PPU (currently just the framebuffer)
 *
 * @param ppu - The PPU to tear down
 */
void ppuDestroy(PPU* ppu);

/**
 * Advance the PPU by a single PPU clock cycle (there are 3 PPU cycles for
 * every 1 CPU cycle). Handles scanline/dot bookkeeping, sets/clears VBlank,
 * requests NMIs, and triggers a full frame render at the start of VBlank.
 *
 * @param ppu - The PPU to step
 */
void ppuStep(PPU* ppu);

/**
 * Handle a CPU read from one of the 8 memory-mapped PPU registers
 * ($2000-$2007, and their mirrors up through $3FFF). Applies any read side
 * effects (e.g. clearing VBlank when PPUSTATUS is read).
 *
 * @param ppu - The PPU being read from
 * @param reg - The register index (0-7), i.e. (addr - 0x2000) % 8
 *
 * @returns The byte the CPU should see on the data bus
 */
uint8_t ppuCpuRead(PPU* ppu, uint16_t reg);

/**
 * Handle a CPU write to one of the 8 memory-mapped PPU registers
 * ($2000-$2007, and their mirrors up through $3FFF).
 *
 * @param ppu - The PPU being written to
 * @param reg - The register index (0-7), i.e. (addr - 0x2000) % 8
 * @param val - The byte the CPU wrote
 */
void ppuCpuWrite(PPU* ppu, uint16_t reg, uint8_t val);

/**
 * Perform an OAM DMA transfer ($4014): copies 256 bytes from CPU memory into
 * the PPU's OAM, starting at the current OAMADDR.
 *
 * @param ppu - The PPU whose OAM is being filled
 * @param page - Pointer to the first of the 256 bytes to copy (i.e. a
 *               pointer to CPU memory at $XX00, where XX is the value
 *               written to $4014)
 */
void ppuOamDma(PPU* ppu, const uint8_t* page);

#endif
