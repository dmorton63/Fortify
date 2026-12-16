#ifndef FORTIFY_SERIAL_H
#define FORTIFY_SERIAL_H

void serial_init(void);
#ifdef __cplusplus
extern "C"
#endif
void serial_write(const char *text);
bool serial_read_char(char *out);

#endif
