/* Freestanding GCC types. MinGW's stddef.h delegates to its Windows CRT. */
#ifndef XNF_NEWLIB_STDDEF_H
#define XNF_NEWLIB_STDDEF_H

typedef __SIZE_TYPE__ size_t;
typedef __PTRDIFF_TYPE__ ptrdiff_t;
typedef __WCHAR_TYPE__ wchar_t;
typedef __WINT_TYPE__ wint_t;
#define NULL ((void *)0)
#define offsetof(type, member) __builtin_offsetof(type, member)

#endif
