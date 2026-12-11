#pragma once
#include <pthread.h>
#include <string>
#include <functional>
#include <string_view>
#include <bitset>
#include <random>
#include <unistd.h>
#include "xwrap.hpp"

#define ALLOW_MOVE_ONLY(clazz) \
clazz(const clazz&) = delete;  \
clazz(clazz &&o) { swap(o); }  \
clazz& operator=(clazz &&o) { swap(o); return *this; }

struct byte_view;
struct heap_data;
class byte_stream;

struct byte_data {
    byte_data() = default;
    byte_data(void *buf, size_t sz) : _buf(static_cast<uint8_t *>(buf)), _sz(sz) {}
    byte_data(uint8_t *buf, size_t sz) : _buf(buf), _sz(sz) {}
    byte_data(const uint8_t *buf, size_t sz) : _buf(const_cast<uint8_t *>(buf)), _sz(sz) {}
    byte_data(const byte_data &) = delete;
    byte_data &operator=(const byte_data &) = delete;
    byte_data(byte_data &&o) noexcept { swap(o); }
    byte_data &operator=(byte_data &&o) noexcept { swap(o); return *this; }
    void swap(byte_data &o) {
        std::swap(_buf, o._buf);
        std::swap(_sz, o._sz);
    }
    uint8_t *buf() { return _buf; }
    const uint8_t *buf() const { return _buf; }
    size_t sz() const { return _sz; }
    std::vector<size_t> patch(byte_view from, byte_view to);
protected:
    uint8_t *_buf = nullptr;
    size_t _sz = 0;
};

struct byte_view {
    byte_view() = default;
    byte_view(const void *buf, size_t sz)
        : _buf(static_cast<const uint8_t *>(buf)), _sz(sz) {}
    const uint8_t *buf() const { return _buf; }
    size_t sz() const { return _sz; }
    const uint8_t *data() const { return _buf; }
    size_t size() const { return _sz; }
    bool contains(byte_view pattern) const;
    bool equals(byte_view o) const;
    heap_data clone() const;
protected:
    const uint8_t *_buf = nullptr;
    size_t _sz = 0;
};

struct heap_data : public byte_data {
    ALLOW_MOVE_ONLY(heap_data)
    heap_data() = default;
    explicit heap_data(size_t sz) : byte_data(calloc(sz, 1), sz) {}
    ~heap_data() { free(_buf); }
    friend byte_stream;
};

struct owned_fd {
    ALLOW_MOVE_ONLY(owned_fd)
    owned_fd() : fd(-1) {}
    owned_fd(int fd) : fd(fd) {}
    ~owned_fd() { close(fd); fd = -1; }
    operator int() { return fd; }
    int release() { int f = fd; fd = -1; return f; }
    void swap(owned_fd &owned) { std::swap(fd, owned.fd); }
private:
    int fd;
};

static inline bool str_starts(std::string_view s, std::string_view ss) {
    return s.size() >= ss.size() && s.compare(0, ss.size(), ss) == 0;
}

__printflike(3, 0) int vssprintf(char *dest, size_t size, const char *fmt, va_list ap);
__printflike(3, 4) int ssprintf(char *dest, size_t size, const char *fmt, ...);
extern "C" size_t strscpy(char *dest, const char *src, size_t size);

#define vsnprintf  __use_vssprintf_instead__
#define snprintf   __use_ssprintf_instead__
#define strlcpy    __use_strscpy_instead__
