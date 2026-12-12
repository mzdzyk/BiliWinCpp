#pragma once

#include <cstdint>
#include <cstring>
#include <string>

namespace biliwin {
namespace detail {

class Md5Engine {
public:
    std::string hex(const std::string& input) {
        reset();
        update(reinterpret_cast<const uint8_t*>(input.data()), input.size());
        const uint64_t originalBits = bits_;
        const uint8_t one = 0x80;
        update(&one, 1);
        const uint8_t zero = 0;
        while (blockLen_ != 56) {
            update(&zero, 1);
        }
        uint8_t length[8];
        for (int i = 0; i < 8; ++i) {
            length[i] = static_cast<uint8_t>((originalBits >> (8 * i)) & 0xFF);
        }
        update(length, 8);

        static const char* digits = "0123456789abcdef";
        std::string out;
        out.reserve(32);
        for (int i = 0; i < 4; ++i) {
            for (int b = 0; b < 4; ++b) {
                const uint8_t byte = static_cast<uint8_t>((state_[i] >> (8 * b)) & 0xFF);
                out.push_back(digits[byte >> 4]);
                out.push_back(digits[byte & 0x0F]);
            }
        }
        return out;
    }

private:
    uint32_t state_[4];
    uint64_t bits_;
    uint8_t block_[64];
    size_t blockLen_;

    static uint32_t rotl(uint32_t x, int n) {
        return (x << n) | (x >> (32 - n));
    }

    static uint32_t le32(const uint8_t* p) {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }

    void reset() {
        state_[0] = 0x67452301u;
        state_[1] = 0xefcdab89u;
        state_[2] = 0x98badcfeu;
        state_[3] = 0x10325476u;
        bits_ = 0;
        blockLen_ = 0;
    }

    void update(const uint8_t* data, size_t len) {
        bits_ += static_cast<uint64_t>(len) * 8;
        while (len > 0) {
            const size_t take = 64 - blockLen_;
            const size_t n = len < take ? len : take;
            std::memcpy(block_ + blockLen_, data, n);
            blockLen_ += n;
            data += n;
            len -= n;
            if (blockLen_ == 64) {
                transform();
                blockLen_ = 0;
            }
        }
    }

    void transform() {
        static const uint32_t K[64] = {
            0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,
            0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
            0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,
            0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
            0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,
            0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
            0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,
            0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
            0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,
            0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
            0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,
            0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
            0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,
            0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
            0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,
            0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u
        };
        static const int S[64] = {
            7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
            5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
            4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
            6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
        };

        uint32_t m[16];
        for (int i = 0; i < 16; ++i) {
            m[i] = le32(block_ + i * 4);
        }

        uint32_t A = state_[0], B = state_[1], C = state_[2], D = state_[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) {
                f = (B & C) | (~B & D);
                g = i;
            } else if (i < 32) {
                f = (D & B) | (~D & C);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = B ^ C ^ D;
                g = (3 * i + 5) % 16;
            } else {
                f = C ^ (B | ~D);
                g = (7 * i) % 16;
            }
            const uint32_t tmp = D;
            D = C;
            C = B;
            B = B + rotl(A + f + K[i] + m[g], S[i]);
            A = tmp;
        }

        state_[0] += A;
        state_[1] += B;
        state_[2] += C;
        state_[3] += D;
    }
};

} // namespace detail

inline std::string md5(const std::string& input) {
    detail::Md5Engine engine;
    return engine.hex(input);
}

} // namespace biliwin
