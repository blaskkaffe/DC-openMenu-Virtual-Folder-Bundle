#pragma once
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>
typedef struct { pthread_t t; } kthread_t;
typedef struct { bool create_detached; size_t stack_size; void* stack_ptr; int prio; const char* label; } kthread_attr_t;
#define PRIO_DEFAULT 10
static inline kthread_t* thd_create_ex(const kthread_attr_t* a, void* (*fn)(void*), void* p) { kthread_t* t = malloc(sizeof(*t)); pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, a->stack_size); int r = pthread_create(&t->t, &at, fn, p); if (r) { free(t); return NULL; } return t; }
static inline int thd_join(kthread_t* t, void** r) { int x = pthread_join(t->t, r); free(t); return x; }
#define thd_sleep(ms) usleep((ms) * 1000)
