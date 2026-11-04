/* The large-card check (card_check.c). gbaSD, GPL-3.0-or-later. */
#ifndef CARD_CHECK_H
#define CARD_CHECK_H
/* Runs the check through FatFs; every output line goes to out. 0: PASS. */
int card_check(void (*out)(const char *));
/* Byte i of /LARGE/SUB/DATA.BIN in card.py's standard tree. */
unsigned char card_data_byte(unsigned long i);
#endif
