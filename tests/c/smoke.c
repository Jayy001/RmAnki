#include <stdio.h>
#include <stdint.h>
uint32_t rmanki_abi_version(void);
int rmanki_backend_smoke(void);
int main(void){printf("abi=%u smoke=%d\n",rmanki_abi_version(),rmanki_backend_smoke());return rmanki_backend_smoke();}
