#pragma once

#include <stdint.h>
// #define assert(condition) if (!(condition)) {*(int *)(0);}

#define KILOBYTES(n) (1024 * n)
#define MEGABYTES(n) (1024 * KILOBYTES(n))
#define GIGABYTES(n) (1024 * MEGABYTES(n))
#define arraycount(arr) (sizeof(arr)/sizeof(arr[0]))

struct Arena {
        void *memory;
        uint64_t size;
        uint64_t capacity;
};

void arena_init(Arena *a, uint32_t capacity);
void arena_clear(Arena *a);
void arena_destroy(Arena *a);

struct StringU8 {
        uint8_t *content;
        uint64_t length;

        bool operator==(StringU8 &rhs);
        bool operator==(const char *rhs);
        bool operator!=(const char *rhs);
        bool operator!=(StringU8 &rhs);
        uint8_t &operator[](int rhs);
};

struct StringSliceU8 {
        uint8_t *content;
        uint64_t length;

        bool operator==(const char *rhs); 
        bool operator==(StringSliceU8 &rhs);
        bool operator!=(const char *rhs);
        bool operator!=(StringSliceU8 &rhs);

};

struct StringU16 {
        uint16_t *content;
        uint64_t length;

        uint16_t &operator[](int rhs);
};

struct StringSliceU16 {
        uint16_t *content;
        uint64_t length;

        bool operator==(const char *rhs); 
        bool operator==(StringSliceU8 &rhs);
        bool operator!=(const char *rhs);
        bool operator!=(StringSliceU8 &rhs);

};

struct StringBuilderU8 {
        uint8_t *content;
        uint64_t length;
        uint64_t capacity;
};

template <typename T>
int64_t __string_to_int_template(T s);

#define string_u8_from_cstring(cstring) \
        (StringU8{ (uint8_t *)(cstring), sizeof(cstring) - 1 })
int string_u8_index_from_match_end(StringU8 string, StringU8 match_string);
StringU8 string_u8_view_after_match_end(StringU8 string, StringU8 match_string);
StringU8 inline string_u8_view_from_match_end(StringU8 string,
                                              StringU8 match_string);
StringU8 string_u8_concat(Arena *a, StringU8 s1, StringU8 s2);
int64_t string_to_int(StringU8 s);

int64_t string_to_int(StringU16 s);
StringU16 string_u16_from_string_u8(Arena *a, StringU8 string);

void string_builder_u8_append(StringBuilderU8 *sb, StringU8 string);
StringU8 string_builder_to_string_u8(StringBuilderU8 *sb);
