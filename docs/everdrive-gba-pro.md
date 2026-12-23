# EverDrive GBA Pro

The Pro differs from the other EverDrives: a microcontroller on the cart owns
the SD card and its file system. A program asks it for files and folders;
sectors are not offered. `cart_read` and `cart_write` therefore fail on this
cart (`cart_kind == CART_EDPRO`), and FatFs itself is not used.

## Using it

1. Compile `src/edgba_pro.c` and `fatfs/ff.c` (and everything else that
   includes `ff.h`) with `-DGBASD_EVERDRIVE_PRO=1`.
2. Keep calling `f_mount`, `f_open`, `f_read`, `f_readdir`, ... as before.
   `ff.c` hands each call to the Pro's functions when `edpro_on` is set.
3. `disk_initialize` returns 0 for `CART_EDPRO` and `STA_NOINIT` for
   `CART_EDPRO_NO_CARD`.
4. Clock: `edpro_clock(bcd)` and `edpro_set_clock(bcd)`: seven BCD bytes in
   the order of the S-3511 chip (year, month, day, 0, hour, minute,
   second).

| Setting | What |
|---|---|
| `GBASD_EVERDRIVE_PRO` | 1: the f_ functions work on this cart (default 0) |
| `GBASD_PRO_MOVE_FN` | name of a `void f(unsigned done, unsigned files)` called before each file while a folder is renamed, for a message on the screen (it must not use files) |
| `GBASD_PRO_POLL_FN` | name of a `void f(void)` called between the pieces of a long read or write, for a player's sound |

Interrupts are off during a transfer. With `ezfo_irq_live` set they stay on:
every handler must then be in RAM, or keep away from ROM code while
`ezfo_busy` is set (the same rule as on the EZ-Flash Omega).

## Differences from FatFs

- Renaming a file copies it and deletes the old one.
- Renaming a folder makes the new folder and moves the files there one by one,
  each deleted only after its copy is complete. It takes as long as copying
  the files, and needs free space for the largest one only. After an error
  everything goes back; after a power cut the files are spread over the two
  folders, none lost. Refused before anything changes: a write-protected file
  in it (`FR_WRITE_PROTECTED`), paths over 255 bytes or more than 16 levels
  (`FR_INVALID_NAME`).
- Truncating a file writes it again.
- `f_getfree` reports 32 GB: the cart does not say how much is free. A full
  card shows as a failed write.
- `obj.sclust` is a hash of the path, enough to tell two open files apart.
- `gbasd_alloc_hint` and the exFAT repair do nothing here (the cart keeps its
  own file system in order).

## How it was tested

On mGBA with a register-level model of the cart
(`tests/models/edgba_pro_model.h`): it answers the commands from a card
image, fails read commands on request, and stops the test when the program
reads the ROM while the cart's controller uses the cart RAM. The apps' own
tests run on it, and `tests/pro_rename/test.py` renames folders with an error
or a power cut at every step. **Not yet confirmed on a real cart**: back up the SD card
first, and please report results.
