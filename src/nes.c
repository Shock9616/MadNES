#include "6502.h"
#include "apu.h"
#include "audio.h"
#include "cartridge.h"
#include "controller.h"
#include "logger.h"
#include "ppu.h"
#include "types.h"
#include "utils.h"
#include "video.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// Pointer to simulator memory
uint8_t* memory;
#define MAX_SIZE 50

// Global cycle count variable for synchronizing the CPU, PPU, and APU
uint64_t cpu_cycles = 0;

int loadFile(uint8_t* mem, int start_addr, const char* file_path);
int intToBin(uint8_t n);
void addAdditionalCycles(Instruction* instr, Processor processor, uint16_t old_PC);
void delayCycles(int cycles);

// --- Graphics pipeline glue -------------------------------------------------
//
// The CPU emulation (6502.c) reads/writes system memory as a flat byte array
// with no notion of memory-mapped I/O, so the PPU's registers ($2000-$3FFF,
// mirrored every 8 bytes, plus OAM DMA at $4014) are wired up here instead,
// around each instruction the main loop executes. This keeps all of that
// glue in the "graphics" part of the codebase rather than touching the CPU
// core.
static bool addrModeTouchesMemory(AddrMode mode);
static bool isReadMnemonic(const char* name);
static bool isWriteMnemonic(const char* name);
static void handlePpuPreRead(PPU* ppu, uint8_t* mem, uint16_t addr);
static int handlePpuPostWrite(PPU* ppu, uint8_t* mem, uint16_t addr, uint64_t current_cycle);
static void triggerNMI(uint8_t** mem, Processor* processor);

// --- Controller glue ---------------------------------------------------
//
// Same story as the PPU above: the CPU core has no concept of memory-mapped
// I/O, so reads/writes touching the controller ports ($4016 for controller
// 1, $4017 for controller 2) are wired up here too.
static void handleControllerPreRead(Controller* p1, Controller* p2, uint8_t* mem, uint16_t addr);
static void handleControllerPostWrite(Controller* p1, Controller* p2, uint8_t* mem, uint16_t addr);

// --- Audio pipeline glue -------------------------------------------------
//
// Same pattern again: $4000-$4013 and $4015 are APU registers, and $4017
// doubles as the APU's frame-counter control on writes (while still being
// controller 2's read port, handled above).
static void handleApuPreRead(APU* apu, uint8_t* mem, uint16_t addr);
static void handleApuPostWrite(APU* apu, uint8_t* mem, uint16_t addr);

#ifndef TEST

int main(int argc, char** argv) {
    bool opt_disassemble = false, opt_run = false, opt_cart = false, opt_emu = false,
         opt_instr = false;

    // Initialize CPU
    Processor processor = {0};
    // Set registers to non-zero default values
    processor.PC = 0x0600;
    processor.S = 0xFF;
    processor.P = 0x30;

    // Initialize PPU (fully set up once we know the cartridge's CHR-ROM and
    // mirroring mode, right before we run the ROM - see below)
    PPU ppu = {0};

    // Initialize Video output (SDL3 window), also set up right before running
    Video video = {0};
    bool video_ready = false;

    // Initialize controllers (player 1 is the only one actually driven by
    // real input right now; player 2 just stays idle/unpressed, which is
    // exactly how a real, disconnected second controller behaves)
    Controller controller1;
    Controller controller2;
    controllerInit(&controller1);
    controllerInit(&controller2);

    // Initialize APU and audio output
    APU apu;
    apuInit(&apu);
    Audio audio = {0};
    bool audio_ready = false;

    // Initialize Cartridge
    Cartridge cartridge;
    cartridge.trainer = NULL;
    cartridge.prg_rom = NULL;
    cartridge.chr_rom = NULL;

    char* data_file = NULL;
    char* rom_file = NULL;

    int arg;
    while ((arg = getopt(argc, argv, "d:r:c:e:i")) != -1) {
        switch (arg) {
            case 'd':
                opt_disassemble = true;
                data_file = optarg;
                break;
            case 'r':
                opt_run = true;
                data_file = optarg;
                break;
            case 'c':
                opt_cart = true;
                rom_file = optarg;
                break;
            case 'e':
                opt_emu = true;
                rom_file = optarg;
                break;
            case 'i':
                opt_instr = true;
                break;
            default:
                fprintf(stderr, "ERROR: Invalid argument: %c\n", optopt);
                return -1;
        }
    }

    // Allocate system memory
    assert(memory == NULL);
    memory = calloc(MEMORY_SPACE, sizeof(uint8_t));
    assert(memory != NULL);
    int prog_line_count = 0;

    if (data_file != NULL) {
        prog_line_count = loadFile(memory, processor.PC, data_file);
    }

    if (opt_disassemble) {
        // Disassemble a 6502 assembly hexdump
        while (prog_line_count > 0) {
            Instruction instr = parseInstruction(memory, processor.PC);
            printInstruction(instr);
            processor.PC += instr.length;
            prog_line_count -= instr.length;
        }
    }
    if (opt_run) {
        // Run a 6502 assembly program hexdump
        processor.halted = false;

        while (processor.PC != 0x0600 + prog_line_count && !processor.halted) {
            // Main loop
            Instruction instr = parseInstruction(memory, processor.PC);
            executeInstruction(instr, &memory, &processor);
            processor.PC += instr.length;
            cpu_cycles += instr.cycles;
        }

        printf("-------- Debug Output --------\n");
        printf("     A=$%02x  X=$%02x  Y=$%02x\n", processor.A, processor.X, processor.Y);
        printf("      SP=$%02x  PC=$%04x\n", processor.S, processor.PC);
        printf("          NV-BDIZC\n");
        printf("          %08d\n", intToBin(processor.P));
        printf("------------------------------\n");
    }
    if (opt_cart) {
        // View ROM file metadata and beginning of PRG-ROM
        int result = loadRom(&cartridge, rom_file);
        if (result != 0) {
            printLog("CART", "Failed to laod rom", "ERROR");
            return EXIT_FAILURE;
        }

        printCartMetadata(&cartridge);

        // Print preview of instructions in PRG-ROM
        printf("\n------------ PRG-ROM Preview -----------\n");
        uint16_t fake_PC = 0;
        while (fake_PC < 10) {
            Instruction instr = parseInstruction(cartridge.prg_rom, fake_PC);
            printInstruction(instr);
            fake_PC += instr.length;
        }
        printf("----------------------------------------\n");
    }
    if (opt_emu) {
        // Run full emulator
        printf("----------------------------------------\n");
        printf("     MadNES: A Crappy NES Emulator\n");
        printf("----------------------------------------\n\n");
        printLog("CART", "Loading ROM...", "INFO");

        int result = loadRom(&cartridge, rom_file);
        if (result != 0) {
            printLog("CART", "Failed to load rom", "ERROR");
            return EXIT_FAILURE;
        }

        printLog("CART", "Success! ROM data loaded!", "INFO");

        printf("\n");
        printCartMetadata(&cartridge);

        // Load the contents of PRG-ROM into memory
        printLog("CART", "Loading PRG-ROM into memory...", "INFO");
        int mapper_num = ((cartridge.flags8 & 0x0F) << 8) | ((cartridge.flags7 & 0xF0) << 4) |
                         (cartridge.flags6 & 0xF0);
        switch (mapper_num) {
            case 0:
                // Mapper 0
                for (int i = 0; i < cartridge.prg_rom_size * 16 * 1024; i++) {
                    memory[0x8000 + i] = cartridge.prg_rom[i];
                }
                printLog("CART", "Finished loading PRG-ROM into memory at $8000! (Mapper 0)",
                         "INFO");
                break;
            default:
                printf("INFO: Support for ROMs using mapper %d has not yet been implemented",
                       mapper_num);
                goto PROGRAM_EXIT;
        }

        uint16_t reset_vector = concatenateBytes(memory[0xFFFD], memory[0xFFFC]);
        processor.PC = reset_vector;

        // Bring up the graphics pipeline now that we know the cartridge's
        // CHR-ROM and nametable mirroring mode
        MirrorMode mirroring;
        if (cartridge.flags6 & 0x08) {
            mirroring = MIRROR_FOUR_SCREEN;
        } else {
            mirroring = (cartridge.flags6 & 0x01) ? MIRROR_VERTICAL : MIRROR_HORIZONTAL;
        }
        size_t chr_rom_bytes = (size_t)cartridge.chr_rom_size * 8 * 1024;
        ppuInit(&ppu, cartridge.chr_rom, chr_rom_bytes, mirroring);

        if (videoInit(&video, "MadNES") != 0) {
            printLog("PPU", "Failed to initialize video output; continuing headless", "WARN");
            video_ready = false;
        } else {
            video_ready = true;
        }

        if (audioInit(&audio) != 0) {
            printLog("APU", "Failed to initialize audio output; continuing silent", "WARN");
            audio_ready = false;
        } else {
            audio_ready = true;
        }

        printf("\n");
        char* prg_start_msg;
        asprintf(&prg_start_msg, "Beginning program execution at $%04x", processor.PC);
        printLog("CPU", prg_start_msg, "INFO");
        printf("\n");

        processor.halted = false;

        // NTSC NES frames arrive at ~60.0988 Hz (~16.639 ms/frame). Track
        // wall-clock time so the emulator can pace itself to real hardware
        // speed at the *frame* boundary - running a full frame's CPU/PPU
        // work as fast as the host allows, then sleeping once for whatever
        // time is left over - rather than trying to pace every single
        // instruction (which doesn't work: OS sleep calls have far coarser
        // granularity than a single instruction's ~1-4 microsecond budget,
        // so the per-call overhead dominates and the whole emulator grinds
        // to a crawl).
        const double NTSC_FRAME_SECONDS = 1.0 / 60.0988;
        struct timespec frame_start;
        clock_gettime(CLOCK_MONOTONIC, &frame_start);

        // Main loop
        while (!processor.halted) {
            uint16_t old_PC = processor.PC;

            // Guard against parseInstruction reading past the end of the
            // 64KB memory buffer (it can look up to 2 bytes ahead of PC for
            // operands). This can't happen with correctly-formed 6502 code,
            // but the CPU core doesn't yet implement every unofficial/illegal
            // opcode, so a stray one can desync execution and send PC
            // wandering off into the interrupt vectors at the very top of
            // memory; better to stop cleanly here than crash.
            if (processor.PC >= 0xFFFD) {
                printLog("CPU", "PC ran off the end of memory (likely due to an unimplemented "
                                 "or unofficial opcode desyncing execution); halting",
                         "ERROR");
                processor.halted = true;
                break;
            }

            Instruction instr = parseInstruction(memory, processor.PC);

            if (opt_instr) {
                // Logging messages
                printInstrLog(instr, processor);
            }

            // Work out (without touching the CPU core) whether this
            // instruction's addressing mode targets a specific memory
            // address, so we can hook PPU-register/OAM-DMA reads and writes
            bool has_mem_addr = addrModeTouchesMemory(instr.addr_mode);
            uint16_t mem_addr = 0;
            if (has_mem_addr) {
                mem_addr = getAddr(instr, memory, processor);
            }

            // Reads of PPU registers (e.g. LDA $2002) can have side effects
            // (clearing VBlank, advancing the VRAM address, etc.), so make
            // sure `memory[mem_addr]` holds the correct value *before* the
            // CPU actually reads it
            if (has_mem_addr && isReadMnemonic(instr.name)) {
                handlePpuPreRead(&ppu, memory, mem_addr);
                handleControllerPreRead(&controller1, &controller2, memory, mem_addr);
                handleApuPreRead(&apu, memory, mem_addr);
            }

            executeInstruction(instr, &memory, &processor);
            processor.PC += instr.length;

            // Writes to PPU registers or OAM DMA are applied *after* the CPU
            // has stored its value into memory as normal
            int dma_stall_cycles = 0;
            if (has_mem_addr && isWriteMnemonic(instr.name)) {
                dma_stall_cycles = handlePpuPostWrite(&ppu, memory, mem_addr, cpu_cycles);
                handleControllerPostWrite(&controller1, &controller2, memory, mem_addr);
                handleApuPostWrite(&apu, memory, mem_addr);
            }

            // Add additional processor cycles if the instruction crosses a page
            addAdditionalCycles(&instr, processor, old_PC);

            for (int i = 0; i < instr.cycles; i++) {
                cpu_cycles++;
                apuStep(&apu);

                for (int j = 0; j < 3; j++) {
                    // Step PPU cycle
                    ppuStep(&ppu);

                    // Handle NMI
                    if (ppu.nmi_pending) {
                        triggerNMI(&memory, &processor);
                        ppu.nmi_pending = false;
                    }
                }
            }

            // Actually stall for OAM DMA's ~513-514 cycles (rather than just
            // bumping a counter), stepping the PPU/checking for NMI exactly
            // as the loop above does, so the CPU and PPU stay in lockstep
            // through the stall the same way they do through every other
            // instruction.
            for (int i = 0; i < dma_stall_cycles; i++) {
                cpu_cycles++;
                apuStep(&apu);

                for (int j = 0; j < 3; j++) {
                    ppuStep(&ppu);

                    if (ppu.nmi_pending) {
                        triggerNMI(&memory, &processor);
                        ppu.nmi_pending = false;
                    }
                }
            }

            if (ppu.frame_ready) {
                // Hand this frame's audio to SDL *before* touching video.
                // audioQueueSamples' whole underrun-avoidance scheme (the
                // lead-buffer cushion in audio.c) is sized around audio
                // being delivered on a steady ~16.6ms cadence, but
                // videoPresentFrame below is not a cheap, fixed-cost call -
                // it uploads a texture, clears/draws the renderer, and then
                // (with vsync on, which is what we actually want for
                // tear-free output) blocks until the display/compositor
                // says the next frame can go out. That wait, plus ordinary
                // GPU-driver/compositor scheduling overhead, varies from
                // frame to frame for reasons that have nothing to do with
                // our own timing (desktop compositors routinely miss a
                // vblank here and there under normal load). With audio
                // queued *after* video, every one of those variances sits
                // directly in front of that frame's audio delivery, so it
                // doesn't take much for a slightly-slow present to eat
                // through the cushion and trigger the pause/rebuild cycle
                // in audio.c - which is exactly the popping described,
                // and it recurs constantly rather than rarely because video
                // presentation runs this same risk on *every single frame*,
                // not just occasionally. Queuing audio first means the
                // frame's samples are safely handed off before any of that
                // video-side variability has a chance to delay them, so
                // audio delivery timing no longer depends on how long
                // presentation happens to take that frame.
                if (audio_ready) {
                    // Drain whatever the APU generated over the frame just
                    // finished and hand it off to SDL for playback.
                    static float sample_scratch[APU_BUFFER_CAPACITY];
                    size_t n = apuGetSamples(&apu, sample_scratch, APU_BUFFER_CAPACITY);
                    audioQueueSamples(&audio, sample_scratch, n);
                }

                if (video_ready) {
                    videoPresentFrame(&video, ppu.framebuffer);

                    // Once per frame - the same granularity real NES
                    // controllers are actually sampled at - pump SDL's event
                    // queue and read the current keyboard state into
                    // controller 1's live button state.
                    uint8_t p1_buttons = 0;
                    if (videoPollInput(&video, &p1_buttons)) {
                        processor.halted = true;
                    }
                    controllerSetButtons(&controller1, p1_buttons);
                }
                ppu.frame_ready = false;

                // Pace to real NTSC NES speed: if this frame's CPU/PPU work
                // finished faster than a real NES would have taken (which,
                // without per-instruction overhead in the way, it easily
                // does), sleep off the difference. This is the only sleep
                // call in the whole main loop - once per frame, not once per
                // instruction - so it stays cheap and precise, and still
                // leaves plenty of room to poll input once per frame (the
                // same granularity real NES controller reads happen at)
                // without adding any extra blocking of its own.
                struct timespec frame_end;
                clock_gettime(CLOCK_MONOTONIC, &frame_end);
                double elapsed = (frame_end.tv_sec - frame_start.tv_sec) +
                                  (frame_end.tv_nsec - frame_start.tv_nsec) / 1e9;
                double remaining = NTSC_FRAME_SECONDS - elapsed;
                if (remaining > 0) {
                    struct timespec sleep_time;
                    sleep_time.tv_sec = (time_t)remaining;
                    sleep_time.tv_nsec = (long)((remaining - (double)sleep_time.tv_sec) * 1e9);
                    nanosleep(&sleep_time, NULL);
                }
                clock_gettime(CLOCK_MONOTONIC, &frame_start);
            }
        }

        // Tear down audio before video: videoDestroy() calls the global
        // SDL_Quit(), which shuts down every SDL subsystem at once
        // (including audio), so the audio stream/device needs to be closed
        // on its own first rather than after that happens.
        if (audio_ready) {
            audioDestroy(&audio);
        }
        if (video_ready) {
            videoDestroy(&video);
        }
        ppuDestroy(&ppu);
    }

PROGRAM_EXIT:
    // Free dynamic memory after run
    if (memory) {
        free(memory);
    }
    if (cartridge.trainer) {
        free(cartridge.trainer);
    }
    if (cartridge.prg_rom) {
        free(cartridge.prg_rom);
    }
    if (cartridge.chr_rom) {
        free(cartridge.chr_rom);
    }

    return EXIT_SUCCESS;
}

#endif

/**
 * Load the contents of a file into emulated system memory
 *
 * @param mem - The byte array to load instructions into.
 * @param start_addr - The start address of the code block in memory.
 * @param file_path - The path to the file to load into memory
 *
 * @returns The number of lines in the file
 */
int loadFile(uint8_t* mem, int start_addr, const char* file_path) {
    FILE* file = fopen(file_path, "r");
    if (!file) {
        fprintf(stderr, "Error: Unable to open file.\n");
        return -1;
    }

    char line[MAX_SIZE];
    int offset = 0;
    int program_size = 0;

    while (fgets(line, MAX_SIZE, file) != NULL) {
        uint8_t byte = (uint8_t)strtol(line, NULL, 16);
        mem[start_addr + offset] = byte;
        offset++;
        program_size++;
    }

    fclose(file);
    return program_size;
}

/**
 * Convert the given 8-bit integer into a base 10 representation of its binary
 * form (e.x. 0xFF -> 11111111)
 * https://stackoverflow.com/a/5488546
 *
 * @param n - The integer to be converted
 *
 * @returns A base 10 representation of n's binary form
 */
int intToBin(uint8_t n) {
    return (n == 0 || n == 1 ? n : ((n % 2) + 10 * intToBin(n / 2)));
}

/**
 * Add additional cycles to the given instruction if it crosses a page
 *
 * @param instr - The instruction to potentially add cycles to
 * @param processor - The struct acting as the system processor
 * @param old_PC - The value of the PC before the instruction was executed
 */
void addAdditionalCycles(Instruction* instr, Processor processor, uint16_t old_PC) {
    // If the address mode is Absolute X, Absolute Y, Indirect Indexed, or
    // Relative, check if a page was crossed and add an extra cycle
    switch (instr->addr_mode) {
        uint16_t addr;
        case ABSX:
            addr = instr->addr;
            if (((addr + processor.X) & 0xFF00) != (addr & 0xFF00)) {
                instr->cycles++;
            }
            break;
        case ABSY:
            addr = instr->addr;
            if (((addr + processor.Y) & 0xFF00) != (addr & 0xFF00)) {
                instr->cycles++;
            }
            break;
        case INDY:
            addr = concatenateBytes(memory[instr->addr + 1], memory[instr->addr]);
            if (((addr + processor.Y) & 0xFF00) != (addr & 0xFF00)) {
                instr->cycles++;
            }
            break;
        case REL:
            if (processor.PC != old_PC + instr->length) {
                // Branch succeeded
                instr->cycles++;

                if ((processor.PC & 0xFF00) != (old_PC & 0xFF00)) {
                    // Page crossed
                    instr->cycles++;
                }
            }
        default:
            break;
    }
}

/**
 * Determine whether the given addressing mode causes an instruction to
 * target a specific memory address (as opposed to operating on a register,
 * an immediate value, or a relative branch offset).
 *
 * @param mode - The addressing mode to check
 *
 * @returns true if the addressing mode resolves to a memory address
 */
static bool addrModeTouchesMemory(AddrMode mode) {
    switch (mode) {
        case IMPL:
        case ACCUM:
        case IMM:
        case REL:
            return false;
        default:
            return true;
    }
}

/**
 * Check whether the given 3-letter mnemonic is one of the instructions that
 * reads a byte from memory (and so could trigger PPU register read side
 * effects, like clearing VBlank when PPUSTATUS is read).
 *
 * @param name - The instruction mnemonic (e.x. "LDA")
 *
 * @returns true if the instruction reads from memory
 */
static bool isReadMnemonic(const char* name) {
    static const char* READ_MNEMONICS[] = {"LDA", "LDX", "LDY", "CMP", "CPX", "CPY", "AND",
                                            "ORA", "EOR", "ADC", "SBC", "BIT", NULL};
    for (int i = 0; READ_MNEMONICS[i] != NULL; i++) {
        if (strcmp(name, READ_MNEMONICS[i]) == 0) {
            return true;
        }
    }
    return false;
}

/**
 * Check whether the given 3-letter mnemonic is one of the instructions that
 * writes a byte to memory (and so could trigger PPU register write side
 * effects, or an OAM DMA transfer).
 *
 * @param name - The instruction mnemonic (e.x. "STA")
 *
 * @returns true if the instruction writes to memory
 */
static bool isWriteMnemonic(const char* name) {
    static const char* WRITE_MNEMONICS[] = {"STA", "STX", "STY", "ASL", "LSR", "ROL",
                                             "ROR", "INC", "DEC", NULL};
    for (int i = 0; WRITE_MNEMONICS[i] != NULL; i++) {
        if (strcmp(name, WRITE_MNEMONICS[i]) == 0) {
            return true;
        }
    }
    return false;
}

/**
 * Before the CPU reads a memory address that's actually mapped to a PPU
 * register, replace the byte it's about to read with the correct value
 * (applying any read side effects along the way), since the CPU core has no
 * concept of memory-mapped I/O.
 *
 * @param ppu - The PPU being read from
 * @param mem - The byte array serving as system memory
 * @param addr - The memory address the CPU is about to read
 */
static void handlePpuPreRead(PPU* ppu, uint8_t* mem, uint16_t addr) {
    if (addr >= 0x2000 && addr <= 0x3FFF) {
        mem[addr] = ppuCpuRead(ppu, (addr - 0x2000) % 8);
    }
}

/**
 * After the CPU writes a byte to a memory address that's actually mapped to
 * a PPU register (or the OAM DMA port at $4014), forward that byte on to the
 * PPU, since the CPU core has no concept of memory-mapped I/O.
 *
 * @param ppu - The PPU being written to
 * @param mem - The byte array serving as system memory
 * @param addr - The memory address the CPU just wrote to
 * @param current_cycle - The total CPU cycle count so far, used only to
 *                         determine OAM DMA's 513-vs-514-cycle stall length
 *
 * @returns The number of *additional* CPU cycles the caller should stall
 *          for (and step the PPU/check for NMI through) beyond the
 *          instruction's own cycle count - nonzero only for OAM DMA ($4014)
 */
static int handlePpuPostWrite(PPU* ppu, uint8_t* mem, uint16_t addr, uint64_t current_cycle) {
    if (addr >= 0x2000 && addr <= 0x3FFF) {
        ppuCpuWrite(ppu, (addr - 0x2000) % 8, mem[addr]);
    } else if (addr == 0x4014) {
        // OAM DMA: copy 256 bytes starting at $XX00, where XX is the value
        // that was just written. On real hardware this also stalls the CPU
        // for 513 cycles (514 if it starts on an odd CPU cycle) while the
        // PPU keeps running - which matters a lot for games like Super
        // Mario Bros that use precise CPU-cycle counting after NMI to know
        // exactly which scanline they're on (for its status-bar split
        // scroll). Previously this only bumped a cycle counter without
        // actually stepping the PPU/stalling the CPU to match, which let
        // the two drift out of sync by ~513 PPU cycles every single frame
        // (SMB does OAM DMA once per frame) - enough to occasionally shift
        // that scanline-timed write to the wrong side of the PPU's
        // per-scanline scroll latch point, which is what caused the
        // background to intermittently flicker back to the wrong scroll
        // position.
        uint16_t page = (uint16_t)mem[addr] << 8;
        ppuOamDma(ppu, &mem[page]);
        return (current_cycle % 2 == 0) ? 513 : 514;
    }
    return 0;
}

/**
 * Before the CPU reads a memory address that's actually a controller port,
 * replace the byte it's about to read with the next bit of that
 * controller's button state, since the CPU core has no concept of
 * memory-mapped I/O.
 *
 * @param p1 - Controller 1, read from $4016
 * @param p2 - Controller 2, read from $4017
 * @param mem - The byte array serving as system memory
 * @param addr - The memory address the CPU is about to read
 */
static void handleControllerPreRead(Controller* p1, Controller* p2, uint8_t* mem, uint16_t addr) {
    if (addr == 0x4016) {
        mem[addr] = controllerRead(p1);
    } else if (addr == 0x4017) {
        mem[addr] = controllerRead(p2);
    }
}

/**
 * After the CPU writes a byte to $4016, forward it on to both controllers'
 * strobe lines (which are wired together on real hardware), since the CPU
 * core has no concept of memory-mapped I/O.
 *
 * @param p1 - Controller 1
 * @param p2 - Controller 2
 * @param mem - The byte array serving as system memory
 * @param addr - The memory address the CPU just wrote to
 */
static void handleControllerPostWrite(Controller* p1, Controller* p2, uint8_t* mem,
                                       uint16_t addr) {
    if (addr == 0x4016) {
        controllerWrite(p1, mem[addr]);
        controllerWrite(p2, mem[addr]);
    }
    // Writes to $4017 control the APU's frame counter, not controller 2
    // (which only has a *read* port at that address) - see
    // handleApuPostWrite below.
}

/**
 * Before the CPU reads $4015 (the only readable APU register - status/
 * length-counter-active bits), replace the byte it's about to read with the
 * current value, since the CPU core has no concept of memory-mapped I/O.
 *
 * @param apu - The APU being read from
 * @param mem - The byte array serving as system memory
 * @param addr - The memory address the CPU is about to read
 */
static void handleApuPreRead(APU* apu, uint8_t* mem, uint16_t addr) {
    if (addr == 0x4015) {
        mem[addr] = apuReadStatus(apu);
    }
}

/**
 * After the CPU writes a byte to an APU register, forward it on to the APU,
 * since the CPU core has no concept of memory-mapped I/O.
 *
 * @param apu - The APU being written to
 * @param mem - The byte array serving as system memory
 * @param addr - The memory address the CPU just wrote to
 */
static void handleApuPostWrite(APU* apu, uint8_t* mem, uint16_t addr) {
    if ((addr >= 0x4000 && addr <= 0x4013) || addr == 0x4015 || addr == 0x4017) {
        apuWriteRegister(apu, addr, mem[addr]);
    }
}

/**
 * Push the processor's state onto the stack and jump to the NMI handler, as
 * a real 6502 does when it receives a non-maskable interrupt. Built entirely
 * out of the 6502 core's existing public API (stackPush, setFlag) so the CPU
 * emulation itself doesn't need to know anything about the PPU.
 *
 * @param mem - The byte array serving as system memory
 * @param processor - The struct acting as the system processor
 */
static void triggerNMI(uint8_t** mem, Processor* processor) {
    stackPush((processor->PC >> 8) & 0xFF, mem, processor);
    stackPush(processor->PC & 0xFF, mem, processor);
    // Push status with the B flag clear and the unused bit set, matching how
    // the 6502 behaves for hardware interrupts
    stackPush((processor->P & ~0x10) | 0x20, mem, processor);
    setFlag('I', true, processor);
    processor->PC = concatenateBytes((*mem)[0xFFFB], (*mem)[0xFFFA]);
}

/**
 * Sleep for the given amount of time
 *
 * @param cycles - the number of cycles to delay for
 */
void delayCycles(int cycles) {
    double delay = (1.0 / 1789773) * cycles;

    struct timespec ts;
    ts.tv_sec = (time_t)delay;
    ts.tv_nsec = (long)((delay - ts.tv_sec) * 1e9);
    nanosleep(&ts, NULL);
}
