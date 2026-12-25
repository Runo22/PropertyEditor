#ifndef MODELA_TYPES_H
#define MODELA_TYPES_H
/* Written by some other tool, in C, and written again whenever that runs. */

typedef double real_T;

typedef struct {
  real_T x;
  real_T y;
} Bus_Pos;

typedef enum { Mode_Off = 0, Mode_On, Mode_Test = 5 } Mode_T;

typedef struct {
  real_T throttle;
  real_T gains[4];
  real_T rotation[3][3];
  const char* labels[2]; /* nothing that RTTR could hold */
  Bus_Pos pos;
  Mode_T mode;
} ExtU_ModelA_T;

#endif
