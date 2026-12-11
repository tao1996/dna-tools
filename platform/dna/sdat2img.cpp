/*
 * sdat2img.cpp — converts Android sparse data image back to raw image.
 * Supports both plain .new.dat and Brotli-compressed .new.dat.br input.
 *
 * Original Python: xpirt, luxi78, howellzhu
 * C++ / Brotli streaming rewrite: blackeangel
 * Refactored into a standalone program (no UtilBase / main.hpp dependency).
 *
 * Build:
 *   # with brotli
 *   g++ -std=c++17 -O2 -DHAVE_BROTLI sdat2img.cpp -o sdat2img -lbrotlidec
 *
 *   # without brotli (auto-detected via __has_include)
 *   g++ -std=c++17 -O2 sdat2img.cpp -o sdat2img
 *
 * Usage:
 *   sdat2img <transfer.list> <input.new.dat[.br]> [output.img]
 *
 *   If [output.img] is omitted, the name is derived from <input>:
 *     system.new.dat     -> system.img
 *     system.new.dat.br  -> system.img
 */

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>


#include <brotli/decode.h>


#if defined(__linux__)
#  include <fcntl.h>
#  include <unistd.h>
#endif


static const uint64_t S2I_BLOCK = 4096;
static const size_t   S2I_CHUNK = 1u << 16;   // 64 KiB


// ── helpers ──────────────────────────────────────────────────────────────────

static bool s2i_has_br_extension(const std::string& path) {
    return path.size() >= 3 &&
           path.compare(path.size() - 3, 3, ".br") == 0;
}

static std::string s2i_derive_output(const std::string& input_path) {
    std::string out = input_path;
    if (s2i_has_br_extension(out)) {
        out.resize(out.size() - 3);          // drop ".br"
    }
    const std::string nd = ".new.dat";
    const auto pos = out.rfind(nd);
    if (pos != std::string::npos) {
        out.replace(pos, nd.size(), ".img");
    } else {
        out += ".img";
    }
    return out;
}

static bool s2i_file_exists(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return f.good();
}


// ── segmented input stream ───────────────────────────────────────────────────
// A .new.dat may be split on device into numbered parts. The main <input> file
// itself is segment 0, and the numbered files are the following parts:
//   <input> (=.0), <input>.1, <input>.2, ... <input>.N
// The shell used to `cat part >> all` before calling sdat2img, which is slow
// and needs twice the disk space for large images. This stream reads the parts
// in order (starting with the main file) and presents them as one continuous
// byte stream, so no merged copy is ever created. When no parts exist it just
// reads the single <input> file.
class S2IInputStream {
public:
    explicit S2IInputStream(const std::string& path) {
        // The main <input> file IS segment 0; <input>.1 .. <input>.99 are the
        // following parts. Concatenation order is:
        //     <input> + <input>.1 + <input>.2 + ... = complete dat stream
        // This matches how devices split a large new.dat (the first chunk keeps
        // the original name, later chunks get .1/.2/... suffixes).
        if (s2i_file_exists(path)) {
            parts_.push_back(path);                    // segment 0
        }
        for (int n = 1; n <= 99; ++n) {
            std::string part = path + "." + std::to_string(n);
            if (!s2i_file_exists(part)) break;
            parts_.push_back(std::move(part));
        }
        if (parts_.empty()) parts_.push_back(path);    // let open() report the error
        index_ = 0;
        gcount_ = 0;
    }

    bool is_segmented() const { return parts_.size() > 1; }
    size_t part_count()  const { return parts_.size(); }
    const std::string& path(size_t i) const { return parts_[i]; }

    // Fill buf with up to n bytes drawn from the current part and, when it is
    // exhausted, from the following parts. gcount() reports bytes actually read.
    void read(char* buf, std::streamsize n) {
        std::streamsize total = 0;
        while (total < n) {
            if (!cur_.is_open()) {
                if (index_ >= parts_.size()) break;   // no more parts
                cur_.open(parts_[index_], std::ios::binary);
                if (!cur_) break;                     // unreadable part -> stop
            }
            const std::streamsize want = n - total;
            cur_.read(buf + total, want);
            const std::streamsize got = cur_.gcount();
            total += got;
            if (got < want) {
                cur_.close();                         // current part exhausted
                cur_.clear();                         // reset eof/fail flags
                ++index_;
            } else {
                break;                                // filled exactly from this part
            }
        }
        gcount_ = total;
    }

    std::streamsize gcount() const { return gcount_; }

    // No-op: parts are closed automatically as we advance / on destruction.
    // Kept so cmd_sdat2img can call in.close() like the old std::ifstream.
    void close() {
        if (cur_.is_open()) {
            cur_.close();
            cur_.clear();
        }
    }

private:
    std::vector<std::string> parts_;
    size_t index_ = 0;
    std::ifstream cur_;
    std::streamsize gcount_ = 0;
};


// ── transfer list ────────────────────────────────────────────────────────────

struct S2ITransfer {
    uint64_t total_blocks = 0;
    std::vector<std::pair<uint64_t, uint64_t>> ranges;   // (start, end) block indices

    uint64_t max_end_block() const {
        uint64_t m = 0;
        for (const auto& r : ranges) if (r.second > m) m = r.second;
        return m;
    }
};

static S2ITransfer s2i_parse_transfer(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open transfer.list: " + path);

    S2ITransfer td;
    std::string line;

    // Line 1: version
    if (!std::getline(in, line))
        throw std::runtime_error("transfer.list is empty");
    int version = 0;
    try { version = std::stoi(line); }
    catch (...) { throw std::runtime_error("Invalid transfer.list version"); }

    // Line 2: total blocks
    if (!std::getline(in, line))
        throw std::runtime_error("transfer.list is truncated");
    try { td.total_blocks = std::stoull(line); }
    catch (...) { td.total_blocks = 0; /* we can recompute from ranges */ }

    // Version >= 2 has two more header lines (stash entries / max stash size).
    // Version 1 doesn't — reading them would eat the first command.
    if (version >= 2) {
        std::getline(in, line);   // stash entries needed simultaneously
        std::getline(in, line);   // max blocks stashed simultaneously
    }

    // Remaining lines: commands
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        if (line.rfind("new ", 0) != 0) continue;   // only 'new' carries payload

        std::istringstream ss(line);
        std::string cmd, range_str;
        ss >> cmd >> range_str;

        // rangeset: first number = count, then pairs (begin, end)
        std::stringstream rs(range_str);
        std::string tok;
        std::vector<uint64_t> nums;
        while (std::getline(rs, tok, ',')) {
            if (tok.empty()) continue;
            nums.push_back(std::stoull(tok));
        }
        if (nums.size() < 3) continue;

        for (size_t i = 1; i + 1 < nums.size(); i += 2)
            td.ranges.emplace_back(nums[i], nums[i + 1]);
    }

    return td;
}


// ── carry-buffer flush ───────────────────────────────────────────────────────

// Walk the ranges list, writing whole BLOCK-sized chunks from `carry`.
// Keeps the < BLOCK tail in place. Returns false if the output write fails.
static bool s2i_flush(std::vector<uint8_t>& carry,
                      size_t& carry_size,
                      std::ofstream& out,
                      const std::vector<std::pair<uint64_t,uint64_t>>& ranges,
                      size_t& ri,
                      uint64_t& cur_blk)
{
    size_t off = 0;

    while (carry_size - off >= S2I_BLOCK && ri < ranges.size()) {
        const uint64_t start      = ranges[ri].first;
        const uint64_t end        = ranges[ri].second;
        const uint64_t range_blks = end - start;

        if (cur_blk >= range_blks) {
            cur_blk = 0;
            ++ri;
            continue;
        }

        const uint64_t avail    = (carry_size - off) / S2I_BLOCK;
        const uint64_t to_write = std::min(range_blks - cur_blk, avail);

        out.seekp(static_cast<std::streamoff>((start + cur_blk) * S2I_BLOCK));
        out.write(reinterpret_cast<const char*>(carry.data() + off),
                  static_cast<std::streamsize>(to_write * S2I_BLOCK));
        if (!out) return false;

        off     += static_cast<size_t>(to_write * S2I_BLOCK);
        cur_blk += to_write;
    }

    const size_t rem = carry_size - off;
    if (rem && off) std::memmove(carry.data(), carry.data() + off, rem);
    carry_size = rem;
    return true;
}


// ── plain .new.dat copy ──────────────────────────────────────────────────────

static int s2i_copy_plain(const S2ITransfer& td,
                          S2IInputStream& in,
                          std::ofstream& out)
{
    std::vector<uint8_t> buf(S2I_BLOCK);
    size_t   ri      = 0;
    uint64_t cur_blk = 0;
    uint64_t written = 0;

    while (ri < td.ranges.size()) {
        in.read(reinterpret_cast<char*>(buf.data()), S2I_BLOCK);
        if (in.gcount() != static_cast<std::streamsize>(S2I_BLOCK)) {
            std::cerr << "\nError: unexpected end of input .new.dat file\n";
            return 1;
        }

        const uint64_t start = td.ranges[ri].first;
        const uint64_t end   = td.ranges[ri].second;

        out.seekp(static_cast<std::streamoff>((start + cur_blk) * S2I_BLOCK));
        out.write(reinterpret_cast<const char*>(buf.data()), S2I_BLOCK);
        if (!out) {
            std::cerr << "\nError: failed to write output image\n";
            return 1;
        }

        if (++cur_blk >= (end - start)) {
            cur_blk = 0;
            ++ri;
        }
        if (++written % 5000 == 0)
            std::cout << "\r " << written << " blocks" << std::flush;
    }

    std::cout << "\r " << written << " blocks written\n";
    return 0;
}


// ── Brotli decompress (streaming, O(1) RAM) ──────────────────────────────────

//#ifdef HAVE_BROTLI
static int s2i_decompress_brotli(const S2ITransfer& td,
                                 S2IInputStream& in,
                                 std::ofstream& out)
{
    BrotliDecoderState* state =
        BrotliDecoderCreateInstance(nullptr, nullptr, nullptr);
    if (!state) {
        std::cerr << "Brotli init failed\n";
        return 1;
    }

    std::vector<uint8_t> inbuf (S2I_CHUNK);
    std::vector<uint8_t> outbuf(S2I_CHUNK);
    std::vector<uint8_t> carry (S2I_CHUNK + S2I_BLOCK);  // worst-case tail

    size_t   carry_size = 0;
    size_t   ri         = 0;
    uint64_t cur_blk    = 0;

    bool finished = false;
    int  rc       = 0;

    while (!finished) {
        in.read(reinterpret_cast<char*>(inbuf.data()), S2I_CHUNK);
        const size_t bytes_read = static_cast<size_t>(in.gcount());

        const uint8_t* next_in  = inbuf.data();
        size_t         avail_in = bytes_read;

        while (true) {
            // All ranges consumed? Stop early — remainder of .br is ignored.
            // This is the fix over the original version, which kept writing
            // into `carry` and could overflow it.
            if (ri >= td.ranges.size()) {
                finished = true;
                break;
            }

            uint8_t* next_out  = outbuf.data();
            size_t   avail_out = S2I_CHUNK;

            BrotliDecoderResult res = BrotliDecoderDecompressStream(
                state, &avail_in, &next_in, &avail_out, &next_out, nullptr);

            const size_t produced = S2I_CHUNK - avail_out;
            if (produced) {
                std::memcpy(carry.data() + carry_size, outbuf.data(), produced);
                carry_size += produced;

                if (!s2i_flush(carry, carry_size, out, td.ranges, ri, cur_blk)) {
                    std::cerr << "\nError: failed to write output image\n";
                    rc = 1;
                    finished = true;
                    break;
                }
                std::cout << "\r range "
                          << std::min(ri + 1, td.ranges.size())
                          << "/" << td.ranges.size() << std::flush;
            }

            if (res == BROTLI_DECODER_RESULT_SUCCESS) {
                finished = true;
                break;
            }
            if (res == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT) {
                if (bytes_read == 0) {
                    std::cerr << "\nError: truncated brotli stream\n";
                    rc = 1;
                    finished = true;
                }
                break;  // refill from input
            }
            if (res == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT) {
                continue;   // keep current input, drain more output
            }
            // BROTLI_DECODER_RESULT_ERROR
            std::cerr << "\nBrotli error: "
                      << BrotliDecoderErrorString(BrotliDecoderGetErrorCode(state))
                      << "\n";
            rc = 1;
            finished = true;
            break;
        }
    }

    BrotliDecoderDestroyInstance(state);

    if (rc == 0 && ri < td.ranges.size()) {
        std::cerr << "\nWarning: not all ranges were written ("
                  << ri << "/" << td.ranges.size() << ")\n";
        rc = 1;
    }

    if (rc == 0)
        std::cout << "\r " << td.ranges.size() << "/"
                  << td.ranges.size() << " ranges written\n";
    return rc;
}
//#endif  // HAVE_BROTLI


// ── help ─────────────────────────────────────────────────────────────────────

static void show_help(const char* exe) {
    std::cout
        << "\nsdat2img\n\n"
           "Usage:\n\n"
           "  " << exe << " <transfer.list> <input.new.dat[.br]> <output.img>\n\n"
           "  transfer.list      transfer list produced by img2sdat\n"
           "  input.new.dat      plain sparse data file\n"
           "  input.new.dat.br   Brotli-compressed sparse data file\n"
           "  output.img         output raw image (default: derived from input)\n\n";
//#ifdef HAVE_BROTLI
    std::cout << " Brotli input is auto-detected by the .br extension.\n\n";
//#else
//    std::cout << " This build has NO brotli support (rebuild with -DHAVE_BROTLI).\n\n";
//#endif
}


// ── main ─────────────────────────────────────────────────────────────────────

int cmd_sdat2img(int argc, char* argv[]) {
    if (argc < 3 || argc > 4) {
        show_help(argv[0]);
        return 1;
    }

    const std::string transfer_path = argv[1];
    const std::string input_path    = argv[2];
    const std::string output_path   = (argc == 4)
                                    ? std::string(argv[3])
                                    : s2i_derive_output(input_path);

    std::cout << "  Transfer : " << transfer_path << "\n"
              << "  Input    : " << input_path    << "\n"
              << "  Output   : " << output_path   << "\n\n";

    // ── Parse transfer list ────────────────────────────────────────────────
    S2ITransfer td;
    try {
        td = s2i_parse_transfer(transfer_path);
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    if (td.ranges.empty()) {
        std::cerr << "Error: transfer list contains no 'new' ranges\n";
        return 1;
    }

    // Image size = max(total_blocks, largest range end) * BLOCK
    const uint64_t max_end  = std::max(td.total_blocks, td.max_end_block());
    const uint64_t img_size = max_end * S2I_BLOCK;

    std::cout << "  Blocks   : " << td.total_blocks << "\n"
              << "  Ranges   : " << td.ranges.size() << "\n"
              << "  Img size : " << img_size << " bytes\n\n";

    // ── Refuse to clobber an existing output ───────────────────────────────
    if (s2i_file_exists(output_path)) {
        std::cerr << "Error: output file already exists: " << output_path << "\n"
                  << "       Remove it, rename it, or pass a different path.\n";
        return 1;
    }

    // ── Open input / output ────────────────────────────────────────────────
    // Auto-detect numbered parts (<input>.1, .2, ...) and stream them as one
    // continuous input; no shell-side cat merge / temp file needed.
    S2IInputStream in(input_path);
    if (in.is_segmented()) {
        std::cout << "  Input    : " << in.part_count() << " segments"
                  << " (streaming merge, no temp file)\n";
    }

    std::ofstream out(output_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "Error: cannot create output: " << output_path << "\n";
        return 1;
    }

    // Pre-allocate to full size
    out.seekp(static_cast<std::streamoff>(img_size - 1));
    out.put('\0');
    out.flush();
    if (!out) {
        std::cerr << "Error: failed to pre-allocate output image\n";
        return 1;
    }

#if defined(__linux__)
    // Hint the kernel that we're reading sequentially. In segmented mode hint
    // every actual part (input_path itself may not exist when only .1/.2 exist).
    for (size_t i = 0; i < in.part_count(); ++i) {
        const int fd = ::open(in.path(i).c_str(), O_RDONLY);
        if (fd >= 0) {
            ::posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
            ::close(fd);
        }
    }
#endif

    // ── Dispatch ───────────────────────────────────────────────────────────
    const bool is_brotli = s2i_has_br_extension(input_path);
    int rc = 0;

    if (is_brotli) {
//#ifdef HAVE_BROTLI
        std::cout << "  Mode     : Brotli decompress (streaming)\n";
        rc = s2i_decompress_brotli(td, in, out);
/*#else
        std::cerr << "Error: input is brotli-compressed but this build has no "
                     "brotli support.\n"
                     "       rebuild with -DHAVE_BROTLI -lbrotlidec\n";
        rc = 1;
#endif*/
    } else {
        std::cout << "  Mode     : plain copy\n";
        rc = s2i_copy_plain(td, in, out);
    }

    out.close();
    in.close();

    if (rc == 0)
        std::cout << "\nDone \u2192 " << output_path << "\n";
    return rc;
}