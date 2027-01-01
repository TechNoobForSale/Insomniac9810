#include <stdint.h>

void data_fill(uint64_t *b, uint64_t words, uint64_t pass);
void data_copy(uint64_t *to, const uint64_t *from, uint64_t words);
uint64_t data_wrong(const uint64_t *b, uint64_t i, uint64_t words, uint64_t pass, uint64_t *is, uint64_t *should);
int data_whose(uint64_t v, uint64_t words, uint64_t *i, uint64_t *pass);
