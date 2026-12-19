#pragma once

#ifdef __cplusplus
#include <ctime>
extern "C" time_t tela_sim_time(time_t* result);
#else
#include <time.h>
time_t tela_sim_time(time_t* result);
#endif

#define time tela_sim_time
