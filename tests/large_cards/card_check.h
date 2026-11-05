/* The large-card check (card_check.c). gbaSD, GPL-3.0-or-later. */
#ifndef CARD_CHECK_H
#define CARD_CHECK_H
/* Runs the check through FatFs; every output line goes to out. 0: PASS. */
int card_check(void (*out)(const char *));
/* Sectors read and read calls, sectors written and write calls so far (the host glue / the ROM count them in
   cart_read), and milliseconds so far (0 where there is no clock). */
extern unsigned long card_check_sectors, card_check_calls, card_check_wsectors, card_check_wcalls;
unsigned long card_check_ms(void);
/* Byte i of /LARGE/SUB/DATA.BIN in card.py's standard tree. */
unsigned char card_data_byte(unsigned long i);
#endif
