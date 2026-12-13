#pragma once
#include <stdbool.h>
#include <stdint.h>

// Exactly one product supplies these hooks. Boot belongs to the IDF main task.
// Once started, both service hooks run serially on one worker.
void product_begin(void);
bool product_storage_ready(void);
bool product_start(void);
void product_tick(unsigned tick, unsigned elapsed_seconds);
void product_poll(void);
