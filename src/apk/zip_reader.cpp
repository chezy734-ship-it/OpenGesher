#include "opengesher/apk.h"
#include <array>

namespace og {

// ============================================================================
// Self-contained RFC 1951 Raw DEFLATE Decompressor (Zero external dependencies)
// ============================================================================
namespace {

struct BitReader {
    const uint8_t* data;
    size_t size;
    size_t byte_pos = 0;
    uint32_t bit_buf = 0;
    int bit_cnt = 0;

    uint32_t read_bits(int n) {
        while (bit_cnt < n) {
            if (byte_pos >= size) return 0;
            bit_buf |= static_cast<uint32_t>(data[byte_pos++]) << bit_cnt;
            bit_cnt += 8;
        }
        uint32_t v = bit_buf & ((1u << n) - 1u);
        bit_buf >>= n;
        bit_cnt -= n;
        return v;
    }

    void align_byte() {
        bit_buf = 0;
        bit_cnt = 0;
    }
};

struct HuffTable {
    static constexpr int MAX_BITS = 15;
    std::array<int, MAX_BITS + 1> count{};
    std::vector<int> symbols;

    bool build(const int* lengths, int num_syms) {
        count.fill(0);
        for (int i = 0; i < num_syms; ++i) {
            if (lengths[i] < 0 || lengths[i] > MAX_BITS) return false;
            if (lengths[i] > 0) count[lengths[i]]++;
        }
        std::array<int, MAX_BITS + 1> offs{};
        int total = 0;
        for (int b = 1; b <= MAX_BITS; ++b) {
            offs[b] = total;
            total += count[b];
        }
        symbols.assign(total, 0);
        for (int i = 0; i < num_syms; ++i) {
            if (lengths[i] > 0) symbols[offs[lengths[i]]++] = i;
        }
        return true;
    }

    int decode(BitReader& br) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= MAX_BITS; ++len) {
            code |= static_cast<int>(br.read_bits(1));
            int c = count[len];
            if (code - c < first) {
                return symbols[index + (code - first)];
            }
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return -1;
    }
};

bool inflate_raw(const uint8_t* src, size_t src_len, std::vector<uint8_t>& out, size_t expected_len) {
    static constexpr int LEN_BASE[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
        35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static constexpr int LEN_EXTRA[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
        3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static constexpr int DIST_BASE[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
        257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static constexpr int DIST_EXTRA[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
        7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static constexpr int CL_ORDER[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    out.clear();
    if (expected_len > 0 && expected_len < 64 * 1024 * 1024) out.reserve(expected_len);

    BitReader br{src, src_len};
    bool final_block = false;

    while (!final_block) {
        final_block = br.read_bits(1) != 0;
        uint32_t btype = br.read_bits(2);

        if (btype == 0) {
            // Uncompressed stored block
            br.align_byte();
            if (br.byte_pos + 4 > br.size) return false;
            uint16_t len = read_u16(br.data + br.byte_pos);
            uint16_t nlen = read_u16(br.data + br.byte_pos + 2);
            br.byte_pos += 4;
            if ((len ^ 0xFFFFu) != nlen || br.byte_pos + len > br.size) return false;
            out.insert(out.end(), br.data + br.byte_pos, br.data + br.byte_pos + len);
            br.byte_pos += len;
        } else if (btype == 1 || btype == 2) {
            HuffTable litlen_tbl, dist_tbl;
            if (btype == 1) {
                int ll[288], dl[32];
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dl[i] = 5;
                litlen_tbl.build(ll, 288);
                dist_tbl.build(dl, 32);
            } else {
                int hlit = static_cast<int>(br.read_bits(5)) + 257;
                int hdist = static_cast<int>(br.read_bits(5)) + 1;
                int hclen = static_cast<int>(br.read_bits(4)) + 4;
                if (hlit > 286 || hdist > 30) return false;

                int cl_lens[19]{};
                for (int i = 0; i < hclen; ++i) cl_lens[CL_ORDER[i]] = static_cast<int>(br.read_bits(3));
                HuffTable cl_tbl;
                if (!cl_tbl.build(cl_lens, 19)) return false;

                std::vector<int> lens(hlit + hdist, 0);
                int idx = 0;
                while (idx < hlit + hdist) {
                    int sym = cl_tbl.decode(br);
                    if (sym < 0) return false;
                    if (sym < 16) {
                        lens[idx++] = sym;
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        int rep = static_cast<int>(br.read_bits(2)) + 3;
                        int prev = lens[idx - 1];
                        while (rep-- > 0 && idx < hlit + hdist) lens[idx++] = prev;
                    } else if (sym == 17) {
                        int rep = static_cast<int>(br.read_bits(3)) + 3;
                        while (rep-- > 0 && idx < hlit + hdist) lens[idx++] = 0;
                    } else if (sym == 18) {
                        int rep = static_cast<int>(br.read_bits(7)) + 11;
                        while (rep-- > 0 && idx < hlit + hdist) lens[idx++] = 0;
                    }
                }
                if (!litlen_tbl.build(lens.data(), hlit) ||
                    !dist_tbl.build(lens.data() + hlit, hdist)) return false;
            }

            while (true) {
                int sym = litlen_tbl.decode(br);
                if (sym < 0) return false;
                if (sym < 256) {
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int lidx = sym - 257;
                    if (lidx < 0 || lidx >= 29) return false;
                    int length = LEN_BASE[lidx] + static_cast<int>(br.read_bits(LEN_EXTRA[lidx]));
                    int dsym = dist_tbl.decode(br);
                    if (dsym < 0 || dsym >= 30) return false;
                    int dist = DIST_BASE[dsym] + static_cast<int>(br.read_bits(DIST_EXTRA[dsym]));
                    if (dist <= 0 || static_cast<size_t>(dist) > out.size()) return false;
                    for (int k = 0; k < length; ++k) {
                        out.push_back(out[out.size() - dist]);
                    }
                }
            }
        } else {
            return false;
        }
    }
    return true;
}

} // namespace

bool ZipReader::open(const std::string& path) {
    file_path_ = path;
    mem_data_.clear();
    entries_.clear();
    std::error_code ec;
    file_size_ = static_cast<size_t>(std::filesystem::file_size(fs_path(path), ec));
    if (ec || file_size_ < 22) {
        OG_LOGE("ZipReader", "Failed to open or invalid ZIP/APK: " + path);
        return false;
    }
    return parse_central_directory_from_file();
}

bool ZipReader::open_memory(std::vector<uint8_t> data) {
    file_path_.clear();
    file_size_ = data.size();
    mem_data_ = std::move(data);
    entries_.clear();
    return parse_central_directory_from_memory();
}

bool ZipReader::read_range(size_t offset, size_t len, std::vector<uint8_t>& out) const {
    if (offset + len > file_size_) return false;
    if (!mem_data_.empty()) {
        out.assign(mem_data_.begin() + offset, mem_data_.begin() + offset + len);
        return true;
    }
    std::ifstream f(fs_path(file_path_), std::ios::binary);
    if (!f) return false;
    f.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    out.resize(len);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(len)));
}

bool ZipReader::parse_cd_buffer(const uint8_t* cd, size_t cd_size, uint16_t total_entries) {
    size_t pos = 0;
    for (uint16_t i = 0; i < total_entries && pos + 46 <= cd_size; ++i) {
        if (read_u32(cd + pos) != 0x02014b50u) break;
        ZipEntry e;
        e.method = read_u16(cd + pos + 10);
        e.crc32 = read_u32(cd + pos + 16);
        e.compressed_size = read_u32(cd + pos + 20);
        e.uncompressed_size = read_u32(cd + pos + 24);
        uint16_t name_len = read_u16(cd + pos + 28);
        uint16_t extra_len = read_u16(cd + pos + 30);
        uint16_t comment_len = read_u16(cd + pos + 32);
        e.local_header_offset = read_u32(cd + pos + 42);

        if (pos + 46 + name_len > cd_size) break;
        e.name.assign(reinterpret_cast<const char*>(cd + pos + 46), name_len);
        entries_[e.name] = e;
        pos += 46 + name_len + extra_len + comment_len;
    }
    return !entries_.empty();
}

bool ZipReader::parse_central_directory_from_file() {
    // Only read the last <= 65557 bytes to find EOCD — zero full-file RAM load!
    size_t tail_len = std::min<size_t>(file_size_, 65557);
    size_t tail_off = file_size_ - tail_len;
    std::vector<uint8_t> tail;
    if (!read_range(tail_off, tail_len, tail)) return false;

    size_t eocd_pos = std::string::npos;
    for (size_t back = 22; back <= tail_len; ++back) {
        size_t pos = tail_len - back;
        if (read_u32(tail.data() + pos) == 0x06054b50u) {
            uint16_t comment_len = read_u16(tail.data() + pos + 20);
            if (pos + 22 + comment_len == tail_len) {
                eocd_pos = pos;
                break;
            }
        }
    }
    if (eocd_pos == std::string::npos) {
        OG_LOGE("ZipReader", "EOCD signature not found");
        return false;
    }

    uint16_t total_entries = read_u16(tail.data() + eocd_pos + 10);
    uint32_t cd_size = read_u32(tail.data() + eocd_pos + 12);
    uint32_t cd_offset = read_u32(tail.data() + eocd_pos + 16);

    std::vector<uint8_t> cd_buf;
    if (!read_range(cd_offset, cd_size, cd_buf)) {
        OG_LOGE("ZipReader", "Central directory out of bounds");
        return false;
    }
    return parse_cd_buffer(cd_buf.data(), cd_buf.size(), total_entries);
}

bool ZipReader::parse_central_directory_from_memory() {
    if (mem_data_.size() < 22) return false;
    size_t max_comment = std::min<size_t>(65535, mem_data_.size() - 22);
    size_t eocd_pos = std::string::npos;
    for (size_t back = 22; back <= 22 + max_comment; ++back) {
        size_t pos = mem_data_.size() - back;
        if (read_u32(mem_data_.data() + pos) == 0x06054b50u) {
            uint16_t comment_len = read_u16(mem_data_.data() + pos + 20);
            if (pos + 22 + comment_len == mem_data_.size()) {
                eocd_pos = pos;
                break;
            }
        }
    }
    if (eocd_pos == std::string::npos) return false;
    uint16_t total_entries = read_u16(mem_data_.data() + eocd_pos + 10);
    uint32_t cd_size = read_u32(mem_data_.data() + eocd_pos + 12);
    uint32_t cd_offset = read_u32(mem_data_.data() + eocd_pos + 16);
    if (static_cast<size_t>(cd_offset) + cd_size > mem_data_.size()) return false;
    return parse_cd_buffer(mem_data_.data() + cd_offset, cd_size, total_entries);
}

bool ZipReader::has_entry(const std::string& name) const {
    return entries_.find(name) != entries_.end();
}

std::vector<std::string> ZipReader::list_entries(const std::string& prefix) const {
    std::vector<std::string> out;
    for (const auto& [k, _] : entries_) {
        if (prefix.empty() || k.rfind(prefix, 0) == 0) {
            out.push_back(k);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool ZipReader::read_entry(const std::string& name, std::vector<uint8_t>& out) const {
    auto it = entries_.find(name);
    if (it == entries_.end()) return false;
    const auto& e = it->second;

    std::vector<uint8_t> lh;
    if (!read_range(e.local_header_offset, 30, lh)) return false;
    if (read_u32(lh.data()) != 0x04034b50u) return false;

    uint16_t name_len = read_u16(lh.data() + 26);
    uint16_t extra_len = read_u16(lh.data() + 28);
    size_t data_offset = static_cast<size_t>(e.local_header_offset) + 30 + name_len + extra_len;

    if (e.method == 0) {
        return read_range(data_offset, e.uncompressed_size, out);
    } else if (e.method == 8) {
        std::vector<uint8_t> compressed;
        if (!read_range(data_offset, e.compressed_size, compressed)) return false;
        if (!inflate_raw(compressed.data(), compressed.size(), out, e.uncompressed_size)) {
            OG_LOGE("ZipReader", "Deflate failed for " + name);
            return false;
        }
        return true;
    }

    OG_LOGW("ZipReader", "Unsupported ZIP compression method " + std::to_string(e.method) + " for " + name);
    return false;
}

} // namespace og
