/******************************************************
**  storage.h - 追加式 Flash 记录层（档 2：单扇区）
**
**  契约: study/43-取件码追加式存储契约.md
**  一条记录 68 字节，顺序写 seq -> payload -> crc -> magic(最后)。
**  扇区写满才擦一次，所以擦除频率从"每次操作"降到"每 1927 次操作"。
**
**  本层只认 56 字节的裸载荷，不认识 CodeEntry —— 码表语义留在 codebox.c。
******************************************************/
#ifndef __STORAGE_H
#define __STORAGE_H

#include "stm32f4xx.h"

#define STORAGE_PAYLOAD       56u          /* CodeEntry[4] = 4 x 14 */
#define STORAGE_REC           68u          /* magic4 + seq4 + payload56 + crc4 */
#define STORAGE_SECTOR_BYTES  131072u      /* Sector 11 = 128KB */
#define STORAGE_SLOTS         (STORAGE_SECTOR_BYTES / STORAGE_REC)   /* 1927 */

/* 扫描扇区、定位最新有效记录与下一个空槽。上电调一次。 */
void     Storage_Init(void);

/* 取最新有效记录的载荷。有有效记录返回 1，否则 0（out 不动）。 */
uint8_t  Storage_Load(uint8_t *out);

/* 追加一条记录。成功返回 1；擦除/编程失败返回 0（调用方保留 RAM 副本）。 */
uint8_t  Storage_Save(const uint8_t *in);

uint32_t Storage_Seq(void);          /* 最新记录的序号，从 1 起，永不重置 */
uint32_t Storage_EraseCount(void);   /* 本次上电以来的擦除次数 */
uint32_t Storage_NextOff(void);      /* 下一个空槽偏移；0xFFFFFFFF = 写满 */

#endif /* __STORAGE_H */
