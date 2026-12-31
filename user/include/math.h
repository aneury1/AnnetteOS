#ifndef _MATH_H
#define _MATH_H
double fabs(double x);
float fabsf(float x);
double sqrt(double x);
double floor(double x);
double ceil(double x);
double fmod(double x, double y);
double ldexp(double x, int exp);
double frexp(double x, int *exp);
double exp(double x);
double log(double x);
double log10(double x);
double pow(double x, double y);
double sin(double x);
double cos(double x);
double tan(double x);
double round(double x);
double trunc(double x);
double fmin(double x, double y);
double fmax(double x, double y);
int isnan(double x);
int isinf(double x);
#endif
