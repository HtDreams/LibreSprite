/* eh_begin.c - inicio de .eh_frame y registro de las tablas de desenrollado.
 * El startup de newlib del SDK de OS4 no registra .eh_frame y libgcc no
 * puede encontrarlas por su cuenta: sin esto, ninguna excepcion C++ se captura.
 * Debe enlazarse el PRIMERO de los objetos; eh_end.c el ULTIMO (tras las librerias). */
static const char __EH_FRAME_BEGIN__[] __attribute__((used, section(".eh_frame"), aligned(4))) = {};
extern void __register_frame_info(const void *, void *);
extern void *__deregister_frame_info(const void *);
static long eh_object[16];   /* struct object de libgcc (6 punteros) con holgura */

int eh_registered = 0;
static void __attribute__((constructor(101))) eh_register(void) {
    eh_registered = 1;
    __register_frame_info(__EH_FRAME_BEGIN__, eh_object);
}
static void __attribute__((destructor(101))) eh_deregister(void) {
    __deregister_frame_info(__EH_FRAME_BEGIN__);
}
