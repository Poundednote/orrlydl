#include "utils.h"

void arena_init(Arena *a, uint32_t capacity) {
        assert(a->memory == nullptr);
        a->size = 0;
        a->capacity = capacity;

        a->memory = VirtualAlloc2(0, 0, capacity, MEM_RESERVE | MEM_COMMIT,
                                  PAGE_READWRITE, nullptr, 0);

        assert(a->memory != nullptr);
}

void arena_clear(Arena *a) {
        a->size = 0;
}

void arena_destroy(Arena *a) {
        assert(a->memory != nullptr);
        VirtualFree(a->memory, 0, MEM_RELEASE);
}

void *arena_alloc(Arena *a, uint64_t size) {
        if (a->memory == nullptr) {
                a->memory = VirtualAlloc2(0, 0, size * 2,
                                          MEM_RESERVE | MEM_COMMIT,
                                          PAGE_READWRITE, nullptr, 0);
        }

        assert(a->size + size < a->capacity);

        void *ptr = (char *)a->memory + a->size;
        a->size += size;
        return ptr;
}

template <typename T>
int64_t __string_to_int_template(T s) {
        int64_t accum = 0;
        int minus_multiplier = 1;
        for (int i = 0; i < s.length; ++i) {
                uint16_t digit = s[i];

                if (i == 0 && digit == '-') {
                        minus_multiplier = -1;
                } else if (digit >= '0' && digit <= '9') {
                        accum = accum * 10 + (digit - '0');
                } else {
                        return 0;
                }
        }

        return accum * minus_multiplier;
}

template <typename T, typename U>
U __string_slice_length_template(T s, uint32_t start_index, uint32_t length = 0)
{
        assert(start_index < s.length);
        T result = s;
        result.content = s.content + start_index;

        assert(length <= s.length - start_index);
        if (length != 0) {
                result.length = length;
        } else {
                result.length -= start_index;
        }

        return result;
}

// TODO(Ray): maybe simdizeee
template <typename T>
bool string_cmp_T(T &lhs, T &rhs) {
        if (lhs.length != rhs.length) {
                return false;
        }

        for (int i = 0; i < lhs.length; ++i) {
                if (lhs.content[i] != rhs.content[i]) {
                        return false;
                }
        }

        return true;
}

template <typename T>
bool string_cmp_T(T &lhs, const char *rhs) {
        const char *character = rhs;
        uint32_t index = 0;
        while (*character != '\0') {
                if (index >= lhs.length) {
                        return false;
                }

                if (lhs.content[index] != *character) {
                        return false;
                }

                ++character;
                ++index;
        }

        if (*character != '\0') return false;

        return true;

}


bool StringU8::operator==(const char *rhs) {
        return string_cmp_T<StringU8>(*this, rhs);
}

bool StringU8::operator==(StringU8 &rhs) {
        return string_cmp_T<StringU8>(*this, rhs);
}

bool StringU8::operator!=(const char *rhs) {
        return !(*this == rhs);
}

bool StringU8::operator!=(StringU8 &rhs) {
        return !(*this == rhs);
}

uint8_t &StringU8::operator[](int rhs) {
        assert(this->length > rhs);
        return this->content[rhs];
}

bool StringSliceU8::operator==(const char *rhs) {
        return string_cmp_T<StringSliceU8>(*this, rhs);
}

bool StringSliceU8::operator==(StringSliceU8 &rhs) {
        return string_cmp_T<StringSliceU8>(*this, rhs);
}

bool StringSliceU8::operator!=(const char *rhs) {
        return !(*this == rhs);
}

bool StringSliceU8::operator!=(StringSliceU8 &rhs) {
        return !(*this == rhs);
}


int string_u8_index_from_match_end(StringU8 string, StringU8 match_string)
{
        assert(match_string.length < string.length);

        uint32_t match_index = 0;
        for (int i = 0; i < string.length; ++i) {
                if (string[i] == match_string[match_index]) {
                        match_index++;
                        if (match_index == match_string.length) {
                                return i;
                        }
                } else {
                        match_index = 0;
                }

        }

        return -1;
}

StringU8 string_u8_view_from_match_end(StringU8 string,
                                              StringU8 match_string)
{
        int new_start_index =
                string_u8_index_from_match_end(string, match_string);

        if (new_start_index == -1) {
                string.length = 0;
        } else {
                string.content += new_start_index;
                string.length -= new_start_index;
        }

        assert(string.length >= 0);

        return string;
}

int64_t string_u8_index_of_char(StringU8 string, char match) {
        for (int i = 0; i < string.length; ++i) {
                if (string.content[i] == match) {
                        return i;
                }
        }

        return -1;
}

StringU8 string_u8_view_after_match_end(StringU8 string, StringU8 match_string)
{
        int new_start_index =
                string_u8_index_from_match_end(string, match_string) + 1;

        if (string.length <= new_start_index) {
                string = {};
        } else if (new_start_index == 0) {
                string = {};
        } else {
                string.content += new_start_index;
                string.length -= new_start_index;
        }
        return string;
}

int64_t string_to_int(StringU8 s) {
        return __string_to_int_template<StringU8>(s);
}

StringSliceU8 string_slice_length(StringU8 s, uint64_t start_index=0, uint64_t length = 0) {
        return __string_slice_length_template<StringU8, StringSliceU8>(s, start_index, length);
}

StringSliceU8 string_u8_slice_to(StringU8 s, StringU8 to_string) {
        int index = string_u8_index_from_match_end(s, to_string);
        return string_slice_length(s, 0, index);
}

StringSliceU8 string_u8_slice_to(StringU8 s, char c) {
        for (int i = 0; i < s.length; ++i) {
                if (s.content[i] == c) {
                        return string_slice_length(s, 0, i);
                }
                
        }
}

StringSliceU8 string_u8_slice_after(StringU8 s, StringU8 after_string) {
        int index = string_u8_index_from_match_end(s, after_string);
        return string_slice_length(s, index+1);
}


uint16_t &StringU16::operator[](int rhs) {
        assert(this->length > rhs);
        return this->content[rhs];
}



int64_t string_to_int64(StringU16 s) {
        return __string_to_int_template<StringU16>(s);
}

StringSliceU16 string_slice_length(StringU16 s, int start_index, uint32_t length = 0) {
        return __string_slice_length_template<StringU16, StringSliceU16>(s, start_index, length);
}

StringU16 string_u16_from_string_u8(Arena *a, StringU8 string) {

        StringU16 result = {};
        int chars_needed = MultiByteToWideChar(CP_UTF8, 0, (LPCCH)string.content,
                                               string.length, NULL, 0);
        result.content = (uint16_t *)arena_alloc(a, chars_needed * (sizeof(uint16_t) + 1));
        result.length = chars_needed;
        result.content[result.length] = 0;

        int chars_written = MultiByteToWideChar(CP_UTF8, 0, (LPCCH)string.content,
                                                string.length, (LPWSTR)result.content,
                                                result.length);

        assert(chars_needed == chars_written);

        return result;
}

StringU8 string_u8_concat(Arena *a, StringU8 s1, StringU8 s2)
{
        StringU8 result = {};
        result.length = s1.length + s2.length;
        result.content = (uint8_t *)arena_alloc(a, result.length + 1);
        uint8_t *current_ptr = result.content;
        for (int i = 0; i < s1.length; ++i) {
                *current_ptr++ = s1.content[i];
        }

        for (int i = 0; i < s2.length; ++i) {
                *current_ptr++ = s2.content[i];
        }

        result.content[result.length] = 0;

        return result;
}


void inline string_builder_u8_init(Arena *a, StringBuilderU8 *sb, uint64_t capacity) {
        sb->capacity = capacity;
        sb->content = (uint8_t *)arena_alloc(a, sb->capacity);
        memset(sb->content, 0, sb->capacity);
}

void string_builder_u8_append(StringBuilderU8 *sb, StringU8 string) {
        assert(sb->length + string.length < sb->capacity);

        for (auto i = 0; i < string.length; ++i) {
                sb->content[sb->length++] = string.content[i];
        }
}

void string_builder_u8_append(StringBuilderU8 *sb, StringSliceU8 string) {
        assert(sb->length + string.length < sb->capacity);

        for (auto i = 0; i < string.length; ++i) {
                sb->content[sb->length++] = string.content[i];
        }
}

StringU8 string_builder_u8_to_string(StringBuilderU8 *sb) {
        StringU8 result = {};
        result.content = sb->content;
        result.length = sb->length;

        return result;
}
