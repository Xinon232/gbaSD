# Troubleshooting: DMA damage and IWRAM placement

The DMA finding below is not handled by gbaSD itself: **the app has to do it.**

## Symptoms

- Noisy audio streamed from the card, flickering graphics, random black screens.
- `cart_read` returns data that differs between two reads, or SuperCard sector checksums do not match.
- Fine on emulators and on the card models in `tests/models/`, wrong on real hardware.

## A running DMA damages SuperCard reads

Measured on a SuperChis Prime with a test ROM built on gbaSD, reading 512 sectors with real data, one setting changed at a time:

| Setting during `cart_read` | Sectors that differed | Bad checksums |
|---|---|---|
| Read routine in slower RAM, ROM timing, prefetch on/off, single sectors, timer interrupt alone | 0 | 0 |
| Sound FIFO DMA running (source in EWRAM) | 191 | 118 |
| Sound DMA and interrupt | 197 | 104 |

An app that stopped its sound DMA but left an HBlank DMA running still got bad sectors. With both stopped: 3606 sectors read, 0 bad.

### Changing the read routine does not help

Measured on the same SuperChis Prime, 512 sectors per row, each way of reading without and with the sound DMA. The routine takes 16 data bits from every fourth 16-bit cart access:

| Unbroken 16-bit accesses per instruction | Without DMA | With sound DMA |
|---|---|---|
| 16 (`ldmia` of 8 registers, gbaSD's reader) | works | damaged |
| 8 (`ldmia` of 4) | works | damaged |
| 4 (`ldmia` of 2) | works | damaged |
| 2 (`ldr`) | fails | fails |
| 1 (`ldrh`) | fails | fails |

Also measured: an HBlank DMA alone damages reads, and a sound DMA whose source is in IWRAM damages them too.

### Cause

This card apparently needs the four accesses of one 16-bit value to arrive as one unbroken run: splitting them into single or paired accesses fails even without DMA. A DMA that takes the bus in the middle of a run breaks it from outside. This fits every test but is a deduction; the cartridge pins were not measured.

The shortest run that works is still damaged by DMA, so **no DMA may run while a SuperCard is read**.

Only the timing matters, not the channel. A DMA that starts and finishes outside `cart_read` is harmless (an immediate DMA3 copy from the main program, for example). Any of DMA 0 to 3 that transfers during a read is not safe, including one already armed for sound, HBlank or VBlank, and one started from an interrupt handler.

### Other carts

From reading the code; **not tested**:

- **EZ-Flash Omega:** the driver copies from a sector buffer by address (`copy_in`), so repeating an address should return the same data. Expected to be unaffected.
- **EverDrive GBA (X5 type):** the data comes from a port, but `src/edgba_driver.c` notes that krikzz's own code reads the same addresses by DMA. Probably tolerant of it.

gbamp3 plays sound while it reads **without any sound DMA**: its timer interrupt writes the FIFOs with the CPU (`sound_irq` / `feed16` in `player/src/main.c`). That is a working pattern for SuperCard.

## What the app must do around `cart_read`

Pick **one** of the two ways.

### A. Stop everything (simplest)

For apps that need no sound or line effects during a read:

```c
u16 ime = REG_IME;  REG_IME = 0;
u16 dma0 = REG_DMA0CNT_H;  REG_DMA0CNT_H = dma0 & 0x7FFF;   // same for DMA 1, 2, 3
unsigned err = cart_read(buffer, lba, count);
REG_DMA0CNT_H = dma0;
REG_IME = ime;
```

### B. Stop the DMA, keep interrupts (sound and line effects go on)

The CPU does the DMA's job while the card is read. **Do not set `REG_IME = 0` here**, or the handlers never run. An outline, not code to paste:

```c
u16 dma0 = REG_DMA0CNT_H, dma1 = REG_DMA1CNT_H;
REG_DMA0CNT_H = dma0 & 0x7FFF;          // line effect off (same for any other DMA in use)
REG_DMA1CNT_H = dma1 & 0x7FFF;          // sound DMA off
start_stand_ins();                      // your code: enable the timer and HBlank interrupts
unsigned err = cart_read(buffer, lba, count);
stop_stand_ins();                       // your code
REG_DMA0SAD = next_line_source();       // continue at the next line, not at the top
REG_DMA1CNT_H = dma1;
REG_DMA0CNT_H = dma0;
```

- Sound: a timer interrupt writes 16 bytes to the FIFO every 16 samples, as gbamp3 does.
- Line effects: an HBlank interrupt writes the next line's values.
- On SuperCard the ROM is hidden during the read, so the interrupt vector, every enabled handler and their data must be in RAM. Disable any other interrupt in `REG_IE` for that time.
- On the Omega, gbaSD masks interrupts for each command. Set `ezfo_irq_live = 1` to keep them, only if every handler is in RAM.

gbaSD uses no DMA channel for its own transfers.

## IWRAM: where gbaSD expects its code

`src/supercard_io.s` puts the sector reader `sc_read_sectors_w0` / `w1` in `.iwram.text`, because it is performance critical. This only helps if the app's linker script maps `.iwram` to `0x03000000` and its startup copies it there. A script that collects `.iwram` into EWRAM silently makes reads slower. Check:

```bash
arm-none-eabi-nm app.elf | grep -E "sc_read_sectors|ezfo"
```

`03xxxxxx` is IWRAM, `02xxxxxx` is EWRAM.

| Setting | What it places |
|---|---|
| (default) | SuperCard sector reader in `.iwram.text` |
| `GBASD_SC_CMD_IN_IWRAM` | SuperCard command routines in IWRAM (default: ROM, Thumb) |
| `GBASD_SC_FAST_FN`, `GBASD_SC_CRC7_FN`, `GBASD_SC_CRC16_FN` | Section of command send, block read and CRC functions |
| `GBASD_SC_WRITE_IN_EWRAM` | Sector writer in EWRAM (default: IWRAM) |
| `EZFO_SECTION`, `EZFO_ISA`, `EZFO_PROBE_SECTION`, `EZFO_OUTER_SECTION` | Omega code; it must run from RAM |

- The EverDrive GBA driver runs from ROM and has no IWRAM setting. Moving its sector copy loop needs a source change.
- IWRAM does not fix DMA damage: a SuperCard reader in IWRAM still got bad sectors with DMA running.
- Short of IWRAM: copy the position-independent sector reader over a block that is idle during reads, call it there, then restore the block.

## Diagnosis checklist

- Count and show: sectors read, checksum mismatches, sectors given up, slowest read.
- Read the same sectors twice and compare. Use sectors with real data, not blank areas.
- Change one thing at a time: each DMA channel, interrupts, code location, WAITCNT.
- Check `GBASD_SC_IDLE_TIMEOUT` and `GBASD_SC_DATA_TIMEOUT`.
- Test on every real cart you support; the card models do not reproduce this.

## The EverDrive GBA Pro behaves differently

A microcontroller on the cart owns the SD card and its file system. The program asks it for files; **sectors are not offered**: `cart_read` and `cart_write` fail (`cart_kind == CART_EDPRO`). Details: [everdrive-gba-pro.md](everdrive-gba-pro.md).

- Build `src/edgba_pro.c`, `fatfs/ff.c` and everything that includes `ff.h` with `-DGBASD_EVERDRIVE_PRO=1`, then keep using `f_mount`, `f_open`, `f_read`.
- The cart writes data into its own memory, not into IWRAM or EWRAM; the GBA copies it from there. DMA handling wrapped around `cart_read` does not cover this path.
- `GBASD_PRO_POLL_FN` names a function called between the pieces of a long transfer, for feeding sound.
- Interrupts are off during a transfer unless `ezfo_irq_live` is set.
- Not tested on real hardware here: whether DMA disturbs its transfers, and its speed.

## Prompt for an LLM: integrating gbaSD

Give the LLM access to your project and this repository, then paste:

```text
Integrate https://github.com/Xinon232/gbasd into this GBA project to read data from the SD card.
Read gbaSD's README, include/gbasd_config.h, docs/ and tests/ before writing code. Then:

1. First build a test bench: mGBA (libmgba) with virtual flashcarts from gbaSD's tests/models
   (SuperCard, EZ-Flash Omega, EverDrive GBA, EverDrive GBA Pro) and a virtual SD card image
   (FAT32 and exFAT). Hook gbaSD up to these as the only way the app reads data.
   Include cases for a missing, slow and failing card.
2. Add gbaSD as a submodule. Use cart_sd_init / cart_read, or FatFs with GBASD_EVERDRIVE_PRO=1.
   Put read routines and interrupt handlers where gbaSD expects them (IWRAM) and prove it
   from the symbol addresses. Code that runs while a cart hides the ROM must be in RAM.
3. While card data moves, no DMA channel may run (sound FIFO, HBlank, VBlank). Stand in for
   sound and line effects with interrupts. Restore every register afterwards.
4. Show a report on screen: sectors read, checksum mismatches, sectors given up,
   slowest read, sound underruns.
5. Also make a small test ROM for real hardware that reads real data twice and compares it,
   with DMA, interrupts, timing and code location switchable one at a time.
6. The virtual carts do not reproduce real timing or bus faults. Say what only real hardware
   can confirm, and never report it as verified. Ask me for the test ROM's results.

Do not change gbaSD's card protocol without evidence from the test ROM. Tell me which parts
are measured, which are assumed, and which are untested.
```
