#ifndef TYPES_H
#define TYPES_H

#include <stdbool.h>
#include <stdint.h>

#define MEMORY_SPACE (0x10000)  // 64kb of memory - the full 6502 address space
                                 // (NOTE: this was previously set to 2000 (2kb),
                                 // which is nowhere near large enough to hold a
                                 // ROM mapped in at $8000, and caused an
                                 // out-of-bounds heap write as soon as PRG-ROM was
                                 // copied into `memory`. It has been corrected here
                                 // since the graphics pipeline depends on the full
                                 // CPU memory map, including the PPU registers
                                 // mirrored across $2000-$3FFF and OAM DMA at $4014.)

// A 6502 processor has 5 registers: A, X, Y, the Stack Pointer, and the Program Counter
typedef struct {
    uint16_t PC;  // Program counter
    uint8_t S;    // Stack pointer
    uint8_t P;    // Status flags NV1BDIZC
    uint8_t A;    // Accumulator
    uint8_t X;    // Index register X
    uint8_t Y;    // Index register Y
    bool halted;  // Only used for debugging purposes
} Processor;

typedef struct {
    // CPU-visible registers
    uint8_t ctrl;    // PPUCTRL register (mapped to $2000, write)
    uint8_t mask;    // PPUMASK register (mapped to $2001, write)
    uint8_t status;  // PPUSTATUS register (mapped to $2002, read)

    uint8_t oam[256];  // Object Attribute Memory (64 sprites, 4 bytes each)
    uint8_t oam_addr;  // OAMADDR register (mapped to $2003, write)

    uint8_t data_buffer;  // PPUDATA (mapped to $2007 read + write)

    // Internal memory
    uint8_t vram[2048];   // Nametables and attribute tables
    uint8_t palette[32];  // Palette data (addrs $3F00-$3FFF, mirrored after $3F1F)

    // VRAM Addressing
    uint16_t v;  // Current VRAM addr
    uint16_t t;  // Temp VRAM addr
    uint8_t x;   // X scroll
    bool w;      // Write toggle

    // Timing
    int scanline;
    int cycle;

    // NMI
    bool nmi_occurred;
    bool nmi_output;
    bool nmi_pending;  // Set by the PPU the instant an NMI should be delivered to
                        // the CPU; consumed (and cleared) by the main loop

    // Cartridge-supplied graphics data / mirroring configuration
    const uint8_t* chr_rom;  // Pattern table data from the cartridge (not owned by the PPU)
    uint8_t chr_ram[8192];   // Used instead of chr_rom for carts with CHR-RAM
    bool use_chr_ram;
    uint8_t mirroring;  // MIRROR_HORIZONTAL, MIRROR_VERTICAL, or MIRROR_FOUR_SCREEN (see ppu.h)

    // CPU/PPU bus glue
    uint8_t bus_latch;  // Last value seen on the PPU data bus (crude open-bus emulation)

    // Frame output
    bool odd_frame;
    bool frame_ready;    // Set once a full frame has been rendered into `framebuffer`
    uint8_t* framebuffer;  // 256*240*4 bytes: one R,G,B,A byte quadruplet per
                            // pixel (matches SDL_PIXELFORMAT_RGBA32's in-memory
                            // byte order on any host endianness), owned by the PPU
} PPU;

// All possible addressing modes in 6502 assembly
typedef enum {
    IMPL,
    ACCUM,
    IMM,
    ZP,
    ZPX,
    ZPY,
    REL,
    ABS,
    ABSX,
    ABSY,
    IND,
    INDX,
    INDY,
} AddrMode;

// Storing information about an instruction in a format that is easier to work with
typedef struct {
    uint8_t opcode;
    AddrMode addr_mode;
    char* name;  // The 3 letter mnemonic of the instruction

    // Possible types of arguments to an instruction
    uint8_t imm;
    uint16_t addr;
    int8_t offset;

    // Instruction metadata
    int length;  // Length of the instruction (in bytes)
    int cycles;  // The number of cycles the instruction takes to execute
} Instruction;

typedef struct {
    uint8_t magic_num[4];  // value of 0x4E45531A indicates a valid NES rom
    uint8_t prg_rom_size;  // 16 KB units
    uint8_t chr_rom_size;  // 8 KB units
    uint8_t flags6;
    uint8_t flags7;
    uint8_t flags8;
    uint8_t flags9;
    uint8_t flags10;
    uint8_t reserved[5];
    uint8_t* trainer;
    uint8_t* prg_rom;
    uint8_t* chr_rom;
} Cartridge;

#endif
