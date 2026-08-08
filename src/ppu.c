/**
 * ppu.c - Emulation of the NES's Picture Processing Unit (2C02).
 *
 * This is a "frame at a time" renderer rather than a cycle-accurate one: the
 * PPU still steps its scanline/dot counters one PPU-clock at a time (matching
 * real hardware timing closely enough to fire VBlank/NMI at the right
 * moment, and to latch scroll changes at the same per-scanline granularity
 * real hardware does - see g_scanline_base_scroll_x below, which is what
 * makes mid-frame horizontal "split scroll" tricks like Super Mario Bros'
 * fixed status bar render correctly), but the actual pixel data for a frame
 * is generated in one shot at the end of VBlank rather than dot-by-dot. This
 * means other mid-frame raster effects (e.g. palette swaps timed to a
 * specific scanline) won't be reproduced perfectly, but background + sprite
 * rendering, including horizontal split-scroll, works correctly.
 */
#include "ppu.h"

#include "logger.h"

#include <stdlib.h>
#include <string.h>

// clang-format off
// The 64-color NES/2C02 master palette, as commonly published on NESdev.
// Index = the 6-bit color value read out of PPU palette RAM.
static const uint8_t NES_PALETTE[64][3] = {
    {84, 84, 84}, {0, 30, 116}, {8, 16, 144}, {48, 0, 136}, {68, 0, 100}, {92, 0, 48}, {84, 4, 0}, {60, 24, 0},
    {32, 42, 0}, {8, 58, 0}, {0, 64, 0}, {0, 60, 0}, {0, 50, 60}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0},
    {152, 150, 152}, {8, 76, 196}, {48, 50, 236}, {92, 30, 228}, {136, 20, 176}, {160, 20, 100}, {152, 34, 32}, {120, 60, 0},
    {84, 90, 0}, {40, 114, 0}, {8, 124, 0}, {0, 118, 40}, {0, 102, 120}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0},
    {236, 238, 236}, {76, 154, 236}, {120, 124, 236}, {176, 98, 236}, {228, 84, 236}, {236, 88, 180}, {236, 106, 100}, {212, 136, 32},
    {160, 170, 0}, {116, 196, 0}, {76, 208, 32}, {56, 204, 108}, {56, 180, 204}, {60, 60, 60}, {0, 0, 0}, {0, 0, 0},
    {236, 238, 236}, {168, 204, 236}, {188, 188, 236}, {212, 178, 236}, {236, 174, 236}, {236, 174, 212}, {236, 180, 176}, {228, 196, 144},
    {204, 210, 120}, {180, 222, 120}, {168, 226, 144}, {152, 226, 180}, {160, 214, 228}, {160, 162, 160}, {0, 0, 0}, {0, 0, 0},
};
// clang-format on

static uint16_t mirrorVramAddr(const PPU* ppu, uint16_t addr);
static uint8_t ppuBusRead(PPU* ppu, uint16_t addr);
static void ppuBusWrite(PPU* ppu, uint16_t addr, uint8_t val);
static uint8_t readPatternByte(PPU* ppu, uint16_t table_base, uint8_t tile_index, int row,
                                bool plane_hi);
static void setPixel(PPU* ppu, int x, int y, uint8_t nes_color_idx);
static void ppuRenderFrame(PPU* ppu);
static void renderBackground(PPU* ppu, uint8_t bg_opaque[PPU_FRAME_HEIGHT][PPU_FRAME_WIDTH]);
static void renderSprites(PPU* ppu, uint8_t bg_opaque[PPU_FRAME_HEIGHT][PPU_FRAME_WIDTH]);
static int computeBaseScrollX(const PPU* ppu);
static int computeBaseScrollY(const PPU* ppu);

// Per-scanline horizontal scroll, latched progressively as the frame is
// stepped through (see the dot-257 handling in ppuStep below), and the
// once-per-frame vertical scroll, latched during the pre-render line. Many
// games - including Super Mario Bros, for its status bar - change the
// horizontal scroll position *mid-frame* (a "split scroll": one scroll value
// for the top few rows, a different one for the rest of the screen). Since
// this renderer draws a whole frame at once rather than dot-by-dot, it can't
// use a single scroll value for the entire frame the way the original
// implementation did - it needs to know what the scroll position actually
// was for *each individual scanline* by the time that scanline "would have"
// been drawn, which is what this table captures.
static int g_scanline_base_scroll_x[PPU_FRAME_HEIGHT];
static int g_frame_base_scroll_y = 0;

// The earliest scanline (0-239) at which an opaque sprite-0 pixel overlapped
// an opaque background pixel in the frame currently being stepped through,
// or -1 if no hit has been found (yet, or at all) this frame. Real hardware
// sets PPUSTATUS's sprite-0-hit bit the instant its rendering beam actually
// reaches that pixel, and many games - including Super Mario Bros, for its
// status bar split - busy-wait on that exact transition to know when it's
// safe to change the scroll position without it affecting rows above the
// split. Since this renderer draws sprites for the whole frame in one batch
// rather than dot-by-dot, it can't discover the hit at the "right" real
// time - but it can figure out *which scanline* it would have happened on
// during that batch pass, record it here, and have ppuStep actually set the
// status bit once real time (i.e. ppu->scanline) catches up to it, which is
// what makes that busy-wait loop see the correct timing.
static int g_sprite0_hit_scanline = -1;

/**
 * Compute the horizontal pixel scroll offset (0-511, spanning both
 * nametables) implied by the PPU's current `t`/`x` registers.
 */
static int computeBaseScrollX(const PPU* ppu) {
    int fine_x = ppu->x & 0x07;
    int coarse_x = ppu->t & 0x1F;
    int nt_x = (ppu->t >> 10) & 0x01;
    return coarse_x * 8 + fine_x + (nt_x ? 256 : 0);
}

/**
 * Compute the vertical pixel scroll offset (0-479, spanning both vertically-
 * adjacent nametables) implied by the PPU's current `t` register.
 */
static int computeBaseScrollY(const PPU* ppu) {
    int fine_y = (ppu->t >> 12) & 0x07;
    int coarse_y = (ppu->t >> 5) & 0x1F;
    int nt_y = (ppu->t >> 11) & 0x01;
    return coarse_y * 8 + fine_y + (nt_y ? 240 : 0);
}

/**
 * Allocate the PPU's framebuffer and put it into its post-reset power-up
 * state.
 */
void ppuInit(PPU* ppu, const uint8_t* chr_rom, size_t chr_rom_size, MirrorMode mirroring) {
    memset(ppu, 0, sizeof(*ppu));

    ppu->scanline = 261;  // Power up on the pre-render line
    ppu->cycle = 0;
    ppu->w = false;
    ppu->nmi_occurred = false;
    ppu->nmi_output = false;
    ppu->nmi_pending = false;
    ppu->mirroring = (uint8_t)mirroring;

    if (chr_rom != NULL && chr_rom_size > 0) {
        ppu->chr_rom = chr_rom;
        ppu->use_chr_ram = false;
    } else {
        ppu->chr_rom = NULL;
        ppu->use_chr_ram = true;
    }

    ppu->framebuffer = calloc((size_t)PPU_FRAME_WIDTH * PPU_FRAME_HEIGHT * 4, sizeof(uint8_t));
    if (ppu->framebuffer == NULL) {
        printLog("PPU", "Failed to allocate framebuffer", "ERROR");
    }
}

/**
 * Free any memory owned by the PPU (currently just the framebuffer)
 */
void ppuDestroy(PPU* ppu) {
    if (ppu->framebuffer) {
        free(ppu->framebuffer);
        ppu->framebuffer = NULL;
    }
}

/**
 * Advance the PPU by a single PPU clock cycle.
 */
void ppuStep(PPU* ppu) {
    ppu->cycle++;
    if (ppu->cycle > 340) {
        ppu->cycle = 0;
        ppu->scanline++;
        if (ppu->scanline > 261) {
            ppu->scanline = 0;
            ppu->odd_frame = !ppu->odd_frame;
        }
    }

    if (ppu->scanline == 241 && ppu->cycle == 1) {
        // Start of VBlank: let the CPU know it can safely poke at PPU
        // memory (this is when games stream in new nametable data via
        // $2006/$2007 and set next frame's scroll via $2005/$2006).
        ppu->status |= 0x80;
        ppu->nmi_occurred = true;

        if (ppu->nmi_output) {
            ppu->nmi_pending = true;
        }
    } else if (ppu->scanline == 261 && ppu->cycle == 1) {
        // Pre-render line: clear VBlank, sprite 0 hit, and sprite overflow
        ppu->status &= ~0x80;
        ppu->status &= ~0x40;
        ppu->status &= ~0x20;
        ppu->nmi_occurred = false;
    } else if (ppu->scanline == 0 && ppu->cycle == 0) {
        // Start of the next visible frame, i.e. the exact instant VBlank
        // (and the CPU's window to touch PPU memory) has fully ended.
        // Render now, using the per-scanline horizontal scroll values and
        // the per-frame vertical scroll value latched below as the frame
        // was stepped through.
        ppuRenderFrame(ppu);
        ppu->frame_ready = true;
    }

    // Apply the sprite-0-hit status bit at the actual scanline it was found
    // to occur at (recorded by the sprite render pass - see
    // g_sprite0_hit_scanline above), rather than all at once when the frame
    // was rendered. Once set it stays set (real hardware doesn't clear it
    // again until the next pre-render line), so it's safe to just check this
    // unconditionally through the rest of the visible frame.
    if (g_sprite0_hit_scanline != -1 && ppu->scanline >= 0 && ppu->scanline <= 239 &&
        ppu->scanline >= g_sprite0_hit_scanline) {
        ppu->status |= 0x40;
    }

    // Real hardware copies the horizontal scroll bits from `t` into the
    // *actively rendering* `v` at dot 257 of every scanline (both visible
    // ones and the pre-render line), which is what makes each scanline use
    // whatever horizontal scroll the game most recently set - including
    // mid-frame "split scroll" changes, like Super Mario Bros switches to
    // partway down the screen to keep its status bar fixed in place while
    // the game area scrolls underneath it. Latch that here, indexed by the
    // scanline it will actually be used to draw (the *next* one).
    if (ppu->cycle == 257 && (ppu->scanline <= 239 || ppu->scanline == 261)) {
        int next_scanline = (ppu->scanline == 261) ? 0 : ppu->scanline + 1;
        if (next_scanline < PPU_FRAME_HEIGHT) {
            g_scanline_base_scroll_x[next_scanline] = computeBaseScrollX(ppu);
        }
    }

    // Real hardware copies the vertical scroll bits from `t` into `v` during
    // dots 280-304 of the pre-render line only, once per frame (vertical
    // split-scroll mid-frame is vanishingly rare and not needed here).
    if (ppu->scanline == 261 && ppu->cycle == 280) {
        g_frame_base_scroll_y = computeBaseScrollY(ppu);
    }
}

/**
 * Handle a CPU read from a memory-mapped PPU register.
 */
uint8_t ppuCpuRead(PPU* ppu, uint16_t reg) {
    uint8_t result = ppu->bus_latch;

    switch (reg) {
        case 2:  // PPUSTATUS
            result = (ppu->status & 0xE0) | (ppu->bus_latch & 0x1F);
            ppu->status &= ~0x80;  // Reading PPUSTATUS clears VBlank...
            ppu->nmi_occurred = false;
            ppu->w = false;  // ...and the PPUSCROLL/PPUADDR write toggle
            break;
        case 4:  // OAMDATA
            result = ppu->oam[ppu->oam_addr];
            break;
        case 7: {  // PPUDATA
            uint16_t addr = ppu->v & 0x3FFF;
            if (addr < 0x3F00) {
                // Reads below the palette are buffered a cycle behind
                result = ppu->data_buffer;
                ppu->data_buffer = ppuBusRead(ppu, addr);
            } else {
                result = ppuBusRead(ppu, addr);
                // The buffer is still updated (with the underlying nametable
                // mirror) even for palette reads
                ppu->data_buffer = ppuBusRead(ppu, addr - 0x1000);
            }
            ppu->v += (ppu->ctrl & 0x04) ? 32 : 1;
            break;
        }
        default:
            // PPUCTRL, PPUMASK, OAMADDR, PPUSCROLL, and PPUADDR are write-only;
            // reading them just returns whatever was last on the bus.
            break;
    }

    ppu->bus_latch = result;
    return result;
}

/**
 * Handle a CPU write to a memory-mapped PPU register.
 */
void ppuCpuWrite(PPU* ppu, uint16_t reg, uint8_t val) {
    ppu->bus_latch = val;

    switch (reg) {
        case 0:  // PPUCTRL
            ppu->ctrl = val;
            ppu->t = (ppu->t & 0xF3FF) | ((uint16_t)(val & 0x03) << 10);
            ppu->nmi_output = (val & 0x80) != 0;
            if (ppu->nmi_output && ppu->nmi_occurred) {
                // Enabling NMIs while VBlank is already set fires one immediately
                ppu->nmi_pending = true;
            }
            break;
        case 1:  // PPUMASK
            ppu->mask = val;
            break;
        case 2:  // PPUSTATUS is read-only; writes have no effect
            break;
        case 3:  // OAMADDR
            ppu->oam_addr = val;
            break;
        case 4:  // OAMDATA
            ppu->oam[ppu->oam_addr] = val;
            ppu->oam_addr++;
            break;
        case 5:  // PPUSCROLL
            if (!ppu->w) {
                ppu->x = val & 0x07;
                ppu->t = (ppu->t & 0xFFE0) | (val >> 3);
                ppu->w = true;
            } else {
                ppu->t = (ppu->t & 0x8FFF) | ((uint16_t)(val & 0x07) << 12);
                ppu->t = (ppu->t & 0xFC1F) | ((uint16_t)(val & 0xF8) << 2);
                ppu->w = false;
            }
            break;
        case 6:  // PPUADDR
            if (!ppu->w) {
                ppu->t = (ppu->t & 0x80FF) | ((uint16_t)(val & 0x3F) << 8);
                ppu->w = true;
            } else {
                ppu->t = (ppu->t & 0xFF00) | val;
                ppu->v = ppu->t;
                ppu->w = false;
            }
            break;
        case 7:  // PPUDATA
            ppuBusWrite(ppu, ppu->v & 0x3FFF, val);
            ppu->v += (ppu->ctrl & 0x04) ? 32 : 1;
            break;
        default:
            break;
    }
}

/**
 * Perform an OAM DMA transfer ($4014).
 */
void ppuOamDma(PPU* ppu, const uint8_t* page) {
    for (int i = 0; i < 256; i++) {
        ppu->oam[(ppu->oam_addr + i) & 0xFF] = page[i];
    }
}

/**
 * Map a nametable address ($2000-$2FFF) onto the PPU's 2KB of physical VRAM
 * according to the cartridge's mirroring mode.
 */
static uint16_t mirrorVramAddr(const PPU* ppu, uint16_t addr) {
    uint16_t offset = addr - 0x2000;  // 0x000 - 0xFFF
    uint16_t table = offset / 0x400;  // Logical nametable 0-3
    uint16_t within = offset % 0x400;
    uint16_t bank;

    switch ((MirrorMode)ppu->mirroring) {
        case MIRROR_VERTICAL:
            bank = table & 0x1;
            break;
        case MIRROR_HORIZONTAL:
            bank = (table >> 1) & 0x1;
            break;
        case MIRROR_FOUR_SCREEN:
        default:
            // The PPU only has 2KB of internal VRAM, which isn't enough for
            // true four-screen mirroring (that requires extra cartridge
            // RAM this emulator doesn't model yet); fall back to vertical.
            bank = table & 0x1;
            break;
    }

    return bank * 0x400 + within;
}

/**
 * Read a byte from the PPU's internal 14-bit address space (pattern tables,
 * nametables, or palette RAM).
 */
static uint8_t ppuBusRead(PPU* ppu, uint16_t addr) {
    addr &= 0x3FFF;

    if (addr < 0x2000) {
        if (ppu->use_chr_ram) {
            return ppu->chr_ram[addr];
        }
        return ppu->chr_rom ? ppu->chr_rom[addr] : 0;
    } else if (addr < 0x3F00) {
        uint16_t mapped = 0x2000 + ((addr - 0x2000) % 0x1000);
        return ppu->vram[mirrorVramAddr(ppu, mapped)];
    } else {
        uint16_t pal = (addr - 0x3F00) & 0x1F;
        if ((pal & 0x03) == 0) {
            pal &= 0x0F;  // $3F10/$14/$18/$1C mirror $3F00/$04/$08/$0C
        }
        return ppu->palette[pal];
    }
}

/**
 * Write a byte to the PPU's internal 14-bit address space.
 */
static void ppuBusWrite(PPU* ppu, uint16_t addr, uint8_t val) {
    addr &= 0x3FFF;

    if (addr < 0x2000) {
        if (ppu->use_chr_ram) {
            ppu->chr_ram[addr] = val;
        }
        // Writes to CHR-ROM are ignored (it's read-only)
    } else if (addr < 0x3F00) {
        uint16_t mapped = 0x2000 + ((addr - 0x2000) % 0x1000);
        ppu->vram[mirrorVramAddr(ppu, mapped)] = val;
    } else {
        uint16_t pal = (addr - 0x3F00) & 0x1F;
        if ((pal & 0x03) == 0) {
            pal &= 0x0F;
        }
        ppu->palette[pal] = val;
    }
}

/**
 * Read one byte (either the "low" or "high" bit-plane) of an 8x8 pattern
 * tile from the given pattern table.
 */
static uint8_t readPatternByte(PPU* ppu, uint16_t table_base, uint8_t tile_index, int row,
                                bool plane_hi) {
    uint16_t addr = table_base + (uint16_t)tile_index * 16 + (uint16_t)row + (plane_hi ? 8 : 0);
    return ppuBusRead(ppu, addr);
}

/**
 * Write a single RGBA pixel into the framebuffer, translating a 6-bit NES
 * palette color index into RGB.
 */
static void setPixel(PPU* ppu, int x, int y, uint8_t nes_color_idx) {
    nes_color_idx &= 0x3F;
    size_t offset = ((size_t)y * PPU_FRAME_WIDTH + x) * 4;
    ppu->framebuffer[offset + 0] = NES_PALETTE[nes_color_idx][0];
    ppu->framebuffer[offset + 1] = NES_PALETTE[nes_color_idx][1];
    ppu->framebuffer[offset + 2] = NES_PALETTE[nes_color_idx][2];
    ppu->framebuffer[offset + 3] = 0xFF;
}

/**
 * Render the background (nametable) layer for the whole frame. Uses the
 * per-scanline horizontal scroll values and per-frame vertical scroll value
 * latched in ppuStep (see g_scanline_base_scroll_x/g_frame_base_scroll_y
 * above) rather than a single scroll snapshot for the whole frame, so that
 * mid-frame "split scroll" tricks (e.g. Super Mario Bros keeping its status
 * bar fixed while the game area scrolls beneath it) render correctly. Also
 * records, per pixel, whether the background pixel drawn was opaque
 * (non-zero color index), which the sprite pass needs for priority and
 * sprite-0-hit handling.
 */
static void renderBackground(PPU* ppu, uint8_t bg_opaque[PPU_FRAME_HEIGHT][PPU_FRAME_WIDTH]) {
    bool show_bg = (ppu->mask & 0x08) != 0;
    bool show_left_bg = (ppu->mask & 0x02) != 0;

    int base_scroll_y = g_frame_base_scroll_y;
    uint16_t pattern_base = (ppu->ctrl & 0x10) ? 0x1000 : 0x0000;

    for (int py = 0; py < PPU_FRAME_HEIGHT; py++) {
        int base_scroll_x = g_scanline_base_scroll_x[py];

        for (int px = 0; px < PPU_FRAME_WIDTH; px++) {
            uint8_t pixel_val = 0;

            if (show_bg && (show_left_bg || px >= 8)) {
                int abs_x = (base_scroll_x + px) % 512;
                int abs_y = (base_scroll_y + py) % 480;
                int nt_x = (abs_x / 256) & 1;
                int nt_y = (abs_y / 240) & 1;
                int logical_nt = nt_y * 2 + nt_x;
                int tile_col = (abs_x % 256) / 8;
                int tile_row = (abs_y % 240) / 8;
                int px_in_tile = abs_x % 8;
                int py_in_tile = abs_y % 8;

                uint16_t nt_addr = 0x2000 + logical_nt * 0x400;
                uint8_t tile_index = ppuBusRead(ppu, nt_addr + tile_row * 32 + tile_col);

                uint16_t attr_addr = nt_addr + 0x3C0 + (tile_row / 4) * 8 + (tile_col / 4);
                uint8_t attr_byte = ppuBusRead(ppu, attr_addr);
                int shift = ((tile_row % 4) / 2) * 4 + ((tile_col % 4) / 2) * 2;
                uint8_t palette_idx = (attr_byte >> shift) & 0x03;

                uint8_t lo = readPatternByte(ppu, pattern_base, tile_index, py_in_tile, false);
                uint8_t hi = readPatternByte(ppu, pattern_base, tile_index, py_in_tile, true);
                int bit = 7 - px_in_tile;
                pixel_val = (((hi >> bit) & 1) << 1) | ((lo >> bit) & 1);

                uint16_t color_addr =
                    (pixel_val == 0) ? 0x3F00 : (uint16_t)(0x3F00 + palette_idx * 4 + pixel_val);
                setPixel(ppu, px, py, ppuBusRead(ppu, color_addr));
            } else {
                setPixel(ppu, px, py, ppuBusRead(ppu, 0x3F00));
            }

            bg_opaque[py][px] = (pixel_val != 0);
        }
    }
}

/**
 * Render the sprite (OAM) layer for the whole frame on top of whatever the
 * background pass already drew, respecting per-sprite priority, the 8
 * sprites-per-scanline hardware limit, and sprite-0 hit detection.
 */
static void renderSprites(PPU* ppu, uint8_t bg_opaque[PPU_FRAME_HEIGHT][PPU_FRAME_WIDTH]) {
    if ((ppu->mask & 0x10) == 0) {
        return;
    }

    bool show_left_sprites = (ppu->mask & 0x04) != 0;
    bool sprite_size_16 = (ppu->ctrl & 0x20) != 0;
    uint16_t sprite_pattern_base = (ppu->ctrl & 0x08) ? 0x1000 : 0x0000;
    int sprite_height = sprite_size_16 ? 16 : 8;

    // Pass 1: figure out, in OAM order, which sprites are actually eligible
    // to be drawn on each scanline (real hardware only draws the first 8
    // sprites per scanline it finds, in OAM order, and sets a status flag if
    // there were more).
    static uint8_t active[64][PPU_FRAME_HEIGHT];
    memset(active, 0, sizeof(active));
    int sprites_per_line[PPU_FRAME_HEIGHT] = {0};
    bool overflow = false;

    for (int i = 0; i < 64; i++) {
        uint8_t sy = ppu->oam[i * 4 + 0];
        int top = sy + 1;  // Sprites are delayed by one scanline on real hardware
        if (top >= 240) {
            continue;
        }
        for (int row = 0; row < sprite_height; row++) {
            int py = top + row;
            if (py < 0 || py >= PPU_FRAME_HEIGHT) {
                continue;
            }
            if (sprites_per_line[py] < 8) {
                active[i][py] = 1;
                sprites_per_line[py]++;
            } else {
                overflow = true;
            }
        }
    }

    if (overflow) {
        ppu->status |= 0x20;
    }

    bool sprite0_hit = false;
    int sprite0_hit_scanline = -1;

    // Pass 2: draw back-to-front (sprite 63 first, sprite 0 last) so lower
    // OAM indices correctly end up on top of higher ones.
    for (int i = 63; i >= 0; i--) {
        uint8_t sy = ppu->oam[i * 4 + 0];
        uint8_t tile = ppu->oam[i * 4 + 1];
        uint8_t attr = ppu->oam[i * 4 + 2];
        uint8_t sx = ppu->oam[i * 4 + 3];

        int top = sy + 1;
        if (top >= 240) {
            continue;
        }

        bool flip_h = (attr & 0x40) != 0;
        bool flip_v = (attr & 0x80) != 0;
        bool behind_bg = (attr & 0x20) != 0;
        uint8_t palette_idx = attr & 0x03;

        uint16_t table_base;
        uint8_t base_tile;
        if (sprite_size_16) {
            table_base = (tile & 0x01) ? 0x1000 : 0x0000;
            base_tile = tile & 0xFE;
        } else {
            table_base = sprite_pattern_base;
            base_tile = tile;
        }

        for (int row = 0; row < sprite_height; row++) {
            int py = top + row;
            if (py < 0 || py >= PPU_FRAME_HEIGHT || !active[i][py]) {
                continue;
            }

            int tile_row = flip_v ? (sprite_height - 1 - row) : row;
            uint8_t tile_for_row = base_tile;
            if (sprite_size_16 && tile_row >= 8) {
                tile_for_row = base_tile + 1;
                tile_row -= 8;
            }

            uint8_t lo = readPatternByte(ppu, table_base, tile_for_row, tile_row, false);
            uint8_t hi = readPatternByte(ppu, table_base, tile_for_row, tile_row, true);

            for (int col = 0; col < 8; col++) {
                int px = sx + col;
                if (px < 0 || px >= PPU_FRAME_WIDTH) {
                    continue;
                }
                if (!show_left_sprites && px < 8) {
                    continue;
                }

                int bit = flip_h ? col : (7 - col);
                uint8_t pixel_val = (((hi >> bit) & 1) << 1) | ((lo >> bit) & 1);
                if (pixel_val == 0) {
                    continue;  // Transparent
                }

                if (i == 0 && bg_opaque[py][px] && px != 255) {
                    sprite0_hit = true;
                    if (sprite0_hit_scanline == -1) {
                        sprite0_hit_scanline = py;
                    }
                }

                if (behind_bg && bg_opaque[py][px]) {
                    continue;  // Background wins priority
                }

                uint16_t color_addr = 0x3F10 + palette_idx * 4 + pixel_val;
                setPixel(ppu, px, py, ppuBusRead(ppu, color_addr));
            }
        }
    }

    // Always update the recorded hit scanline for this frame - including
    // resetting it to "no hit" (-1) when there wasn't one, so a hit from a
    // previous frame doesn't linger and get misapplied to this one.
    g_sprite0_hit_scanline = sprite0_hit ? sprite0_hit_scanline : -1;
}

/**
 * Render a complete 256x240 frame into `ppu->framebuffer` from the PPU's
 * current memory/register state.
 */
static void ppuRenderFrame(PPU* ppu) {
    static uint8_t bg_opaque[PPU_FRAME_HEIGHT][PPU_FRAME_WIDTH];

    if (ppu->framebuffer == NULL) {
        return;
    }

    renderBackground(ppu, bg_opaque);
    renderSprites(ppu, bg_opaque);
}
