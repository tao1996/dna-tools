#pragma once
#include <sys/uio.h>
#include <cstdio>
#include <memory>
#include "misc.hpp"

struct out_stream {
    virtual bool write(const void *buf, size_t len) = 0;
    virtual ~out_stream() = default;
};
using out_strm_ptr = std::unique_ptr<out_stream>;

class filter_out_stream : public out_stream {
public:
    filter_out_stream(out_strm_ptr &&base) : base(std::move(base)) {}
    bool write(const void *buf, size_t len) override;
protected:
    out_strm_ptr base;
};

class chunk_out_stream : public filter_out_stream {
public:
    chunk_out_stream(out_strm_ptr &&base, size_t buf_sz, size_t chunk_sz)
    : filter_out_stream(std::move(base)), chunk_sz(chunk_sz), data(buf_sz) {}
    chunk_out_stream(out_strm_ptr &&base, size_t buf_sz = 4096)
    : chunk_out_stream(std::move(base), buf_sz, buf_sz) {}
    bool write(const void *buf, size_t len) final;
protected:
    void finalize();
    virtual bool write_chunk(const void *buf, size_t len, bool final);
    size_t chunk_sz;
private:
    size_t buf_off = 0;
    heap_data data;
};

struct in_stream {
    virtual ssize_t read(void *buf, size_t len) = 0;
    ssize_t readFully(void *buf, size_t len);
    virtual ~in_stream() = default;
};

struct stream : public out_stream, public in_stream {};
using stream_ptr = std::unique_ptr<stream>;

class byte_stream : public stream {
public:
    byte_stream(heap_data &data) : _data(data) {}
    ssize_t read(void *buf, size_t len) override;
    bool write(const void *buf, size_t len) override;
private:
    heap_data &_data;
    size_t _pos = 0;
    size_t _cap = 0;
    void resize(size_t new_sz, bool zero = false);
};

class file_stream : public stream {
public:
    bool write(const void *buf, size_t len) final;
protected:
    virtual ssize_t do_write(const void *buf, size_t len) = 0;
};

class fd_stream : public file_stream {
public:
    fd_stream(int fd) : fd(fd) {}
    ssize_t read(void *buf, size_t len) override;
protected:
    ssize_t do_write(const void *buf, size_t len) override;
private:
    int fd;
};
