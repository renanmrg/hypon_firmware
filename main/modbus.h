#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

// Tipos de dado suportados na decodificacao
typedef enum {
    MB_U16 = 0,     // 1 registrador, sem sinal
    MB_S16,         // 1 registrador, com sinal
    MB_U32,         // 2 registradores
    MB_S32,         // 2 registradores
    MB_F32,         // 2 registradores, IEEE754
    MB_ASCII,       // N registradores, 2 chars cada
} mb_type_t;

// Ordem das words em tipos de 32 bits
typedef enum {
    MB_WORD_HIGH_FIRST = 0,   // word alta no menor endereco
    MB_WORD_LOW_FIRST,        // word baixa no menor endereco
} mb_word_order_t;

#define MB_ADDR_UNKNOWN     0
#define MB_ADDR_MIN         1
#define MB_ADDR_MAX         16
#define MB_MAX_REGS         64

// Contadores de diagnostico
typedef struct {
    uint32_t requests;
    uint32_t timeouts;
    uint32_t crc_errors;
    uint32_t exceptions;
    uint32_t consecutive_failures;
} mb_stats_t;

esp_err_t mb_init(void);

// Endereco do escravo. 0 = ainda nao descoberto.
uint8_t   mb_get_slave_addr(void);
void      mb_set_slave_addr(uint8_t addr);
void      mb_reset_slave_addr(void);

// Varre 1..16 procurando um escravo que responda ao registrador de teste.
uint8_t   mb_scan_slave(uint16_t probe_reg);

// Leitura crua de holding registers (FC03)
esp_err_t mb_read_holding(uint16_t addr, uint16_t count, uint16_t *regs_out);

// Decodificacao
uint16_t  mb_dec_u16(const uint16_t *w);
int16_t   mb_dec_s16(const uint16_t *w);
uint32_t  mb_dec_u32(const uint16_t *w, mb_word_order_t order);
int32_t   mb_dec_s32(const uint16_t *w, mb_word_order_t order);
float     mb_dec_f32(const uint16_t *w, mb_word_order_t order);
void      mb_dec_ascii(const uint16_t *w, int nregs, char *out, size_t out_len);

const mb_stats_t *mb_get_stats(void);