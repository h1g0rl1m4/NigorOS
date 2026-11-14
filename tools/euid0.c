/* Só para o ensaio visual do login no Xephyr: faz o processo acreditar que é
 * root para ele desenhar o ecrã. Não dá privilégio nenhum (o PAM e o arranque
 * da sessão falhariam). Nunca instalar. cc -shared -fPIC euid0.c -o euid0.so */
unsigned geteuid(void) { return 0; }
