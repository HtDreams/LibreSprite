/* eh_end.c - terminador de .eh_frame (longitud 0), como __FRAME_END__ de crtstuff */
static const int __FRAME_END__[] __attribute__((used, section(".eh_frame"), aligned(4))) = {0};
