// GoldenNote - Encode the Disco stage and launcher icons.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#define STB_IMAGE_IMPLEMENTATION
#include "../../src/third_party/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"
#include "bc7enc/bc7enc.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
using namespace std;
using Pixel = array<uint8_t, 4>;
using Image = vector<Pixel>;
void png(string path, const Image &img, int width)
{
    if (!stbi_write_png(path.c_str(), width, img.size() / width, 4, img.data(), 0))
        throw runtime_error(path);
}
vector<uint8_t> png_bytes(const Image &img, int width)
{
    vector<uint8_t> out;
    auto write = [](void *ctx, void *data, int size)
    {
        auto *buf = static_cast<vector<uint8_t> *>(ctx);
        auto *bytes = static_cast<const uint8_t *>(data);
        buf->insert(buf->end(), bytes, bytes + size);
    };
    if (!stbi_write_png_to_func(write, &out, width, img.size() / width, 4, img.data(), 0))
        throw runtime_error("png encode");
    return out;
}
Image downsample(const Image &src, int src_w, int dst_w)
{

    const int src_h = src.size() / src_w;
    const int dst_h = (src_h * dst_w + src_w / 2) / src_w;
    Image dst(dst_w * dst_h);
    for (int y = 0; y < dst_h; ++y)
        for (int x = 0; x < dst_w; ++x)
        {
            const int x0 = x * src_w / dst_w, x1 = (x + 1) * src_w / dst_w;
            const int y0 = y * src_h / dst_h, y1 = (y + 1) * src_h / dst_h;
            float r = 0, g = 0, b = 0, a = 0;
            for (int dy = y0; dy < y1; ++dy)
                for (int dx = x0; dx < x1; ++dx)
                {
                    const Pixel &p = src[dy * src_w + dx];
                    float pa = p[3] / 255.f;
                    r += p[0] * pa;
                    g += p[1] * pa;
                    b += p[2] * pa;
                    a += pa;
                }
            float avg_a = a / ((x1 - x0) * (y1 - y0));
            auto clamp_u8 = [](float v) { return uint8_t(clamp(v + .5f, 0.f, 255.f)); };
            if (avg_a > 1e-4f)
                dst[y * dst_w + x] = {clamp_u8(r / a), clamp_u8(g / a), clamp_u8(b / a),
                                      clamp_u8(avg_a * 255.f)};
            else
                dst[y * dst_w + x] = {0, 0, 0, 0};
        }
    return dst;
}
vector<uint8_t> ico_dib(const Image &img, int size)
{
    // 40-byte BITMAPINFOHEADER + bottom-up 32-bit BGRA pixels + 1-bit AND mask.
    const int mask_stride = ((size + 31) / 32) * 4;
    const int pixel_bytes = size * size * 4;
    const int mask_bytes = mask_stride * size;
    vector<uint8_t> out(40 + pixel_bytes + mask_bytes, 0);
    auto u32 = [&](size_t off, uint32_t v)
    {
        out[off] = v & 0xff;
        out[off + 1] = (v >> 8) & 0xff;
        out[off + 2] = (v >> 16) & 0xff;
        out[off + 3] = (v >> 24) & 0xff;
    };
    auto u16 = [&](size_t off, uint16_t v)
    {
        out[off] = v & 0xff;
        out[off + 1] = (v >> 8) & 0xff;
    };
    u32(0, 40);
    u32(4, size);
    u32(8, size * 2); // XOR + AND height
    u16(12, 1);
    u16(14, 32);
    u32(20, pixel_bytes + mask_bytes);
    size_t p_off = 40;
    size_t m_off = 40 + pixel_bytes;
    for (int y = size - 1; y >= 0; --y)
    {
        int row = size - 1 - y;
        for (int x = 0; x < size; ++x)
        {
            const Pixel &p = img[y * size + x];
            out[p_off++] = p[2];
            out[p_off++] = p[1];
            out[p_off++] = p[0];
            out[p_off++] = p[3];
            if (p[3] < 128)
                out[m_off + row * mask_stride + (x / 8)] |= uint8_t(0x80 >> (x % 8));
        }
    }
    return out;
}
void write_ico(const string &path, const Image &rounded512, const string &preview_dir)
{
    constexpr int sizes[] = {16, 32, 48, 64, 256};
    vector<vector<uint8_t>> frames;
    for (int s : sizes)
    {
        Image scaled = downsample(rounded512, 512, s);
        if (s == 16 || s == 32 || s == 256)
            png(preview_dir + "win-" + to_string(s) + ".png", scaled, s);
        frames.push_back(s == 256 ? png_bytes(scaled, s) : ico_dib(scaled, s));
    }
    vector<uint8_t> ico(6 + frames.size() * 16, 0);
    auto u16 = [&](size_t off, uint16_t v)
    {
        ico[off] = v & 0xff;
        ico[off + 1] = (v >> 8) & 0xff;
    };
    auto u32 = [&](size_t off, uint32_t v)
    {
        ico[off] = v & 0xff;
        ico[off + 1] = (v >> 8) & 0xff;
        ico[off + 2] = (v >> 16) & 0xff;
        ico[off + 3] = (v >> 24) & 0xff;
    };
    u16(2, 1);
    u16(4, uint16_t(frames.size()));
    uint32_t offset = uint32_t(ico.size());
    for (size_t i = 0; i < frames.size(); ++i)
    {
        size_t e = 6 + i * 16;
        ico[e] = sizes[i] == 256 ? 0 : uint8_t(sizes[i]);
        ico[e + 1] = sizes[i] == 256 ? 0 : uint8_t(sizes[i]);
        u16(e + 4, 1);
        u16(e + 6, 32);
        u32(e + 8, uint32_t(frames[i].size()));
        u32(e + 12, offset);
        offset += uint32_t(frames[i].size());
    }
    for (const auto &f : frames)
        ico.insert(ico.end(), f.begin(), f.end());
    ofstream out;
    out.exceptions(ios::failbit | ios::badbit);
    out.open(path, ios::binary);
    out.write(reinterpret_cast<const char *>(ico.data()), ico.size());
    out.close();
}
void dds(string path, const Image &img)
{
    constexpr int width = 3840, height = 2160;
    static_assert(endian::native == endian::little);
    // DDS_HEADER with linear size, one level, FOURCC DX10 and DDSCAPS_TEXTURE.
    uint32_t header[37] = {0x20534444, 124, 0x81007, height, width, width * height, 0, 1};
    header[19] = 32;
    header[20] = 4;
    header[21] = 0x30315844;
    header[27] = 0x1000;
    header[32] = 98;
    header[33] = 3;
    header[35] = 1; // BC7_UNORM, 2D, one surface
    vector<uint8_t> blocks(width * height);
    bc7enc_compress_block_params params;
    bc7enc_compress_block_params_init(&params);
    bc7enc_compress_block_params_init_linear_weights(&params);
    const int workers = clamp(thread::hardware_concurrency(), 1u, 16u);
    vector<jthread> threads;
    for (int i = 0; i < workers; ++i)
        threads.emplace_back(
            [&, i]
            {
                for (int y = i * 4; y < height; y += workers * 4)
                    for (int x = 0; x < width; x += 4)
                    {
                        Pixel tile[16];
                        for (int row = 0; row < 4; ++row)
                            copy_n(&img[(y + row) * width + x], 4, tile + row * 4);
                        bc7enc_compress_block(blocks.data() + y * width + x * 4, tile, &params);
                    }
            });
    threads.clear();
    ofstream out;
    out.exceptions(ios::failbit | ios::badbit);
    out.open(path, ios::binary);
    out.write(reinterpret_cast<char *>(header), sizeof(header));
    out.write(reinterpret_cast<char *>(blocks.data()), blocks.size());
    out.close();
}

Image read_png(const char *path, int width, int height)
{
    int w, h, channels;
    auto *pixels = stbi_load(path, &w, &h, &channels, 4);
    if (!pixels || w != width || h != height)
    {
        stbi_image_free(pixels);
        throw runtime_error(path);
    }
    Image img(w * h);
    memcpy(img.data(), pixels, img.size() * sizeof(Pixel));
    stbi_image_free(pixels);
    return img;
}

void launcher_icons()
{
    Image icon = read_png("assets/branding/icon.png", 512, 512);
    png("sce_sys/icon0.png", icon, 512);
    // The console masks its own corners. Give the desktop icon a rounded tile.
    for (int y = 0; y < 512; ++y)
        for (int x = 0; x < 512; ++x)
        {
            float dx = max(0.f, abs(x - 255.5f) - 152);
            float dy = max(0.f, abs(y - 255.5f) - 152);
            icon[y * 512 + x][3] = 255 * clamp(104.5f - hypotf(dx, dy), 0.f, 1.f);
        }
    write_ico("pc/windows/GoldenNote.ico", icon, "build/artwork/");
}

void stage()
{
    constexpr int width = 3840, height = 2160;
    const Image background = read_png("assets/branding/stage.png", width / 2, height / 2);
    Image img(width * height);
    // Interpolate the 1080p game background for the 4K launcher.
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            int a = x / 2, b = min((x + 1) / 2, width / 2 - 1);
            int top = y / 2 * (width / 2), bottom = min((y + 1) / 2, height / 2 - 1) * (width / 2);
            for (int c = 0; c < 4; ++c)
                img[y * width + x][c] =
                    (background[top + a][c] + background[top + b][c] + background[bottom + a][c] +
                     background[bottom + b][c] + 2) /
                    4;
        }

    // The shell overlays its own title on pic0. Only the launch screen carries the logo.
    png("build/artwork/pic0.png", img, width);
    dds("sce_sys/pic0.dds", img);
    constexpr int w = 2176, h = 723;
    const Image logo = read_png("assets/branding/logo.png", w, h);
    // Keep the phone image within the LAN page's 64 KiB per-file budget.
    auto phone = downsample(logo, w, 435);
    for (auto &p : phone)
        for (int i = 0; i < 3; ++i)
            p[i] = (p[i] >> 3) * 255 / 31;
    png("assets/phone/logo.png", phone, 435);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const Pixel &src = logo[y * w + x];
            Pixel &dst = img[((height - h) / 2 + y) * width + (width - w) / 2 + x];
            for (int c = 0; c < 3; ++c)
                dst[c] = (src[c] * src[3] + dst[c] * (255 - src[3]) + 127) / 255;
        }
    png("build/artwork/pic1.png", img, width);
    dds("sce_sys/pic1.dds", img);
}
} // namespace

int main()
{
    bc7enc_compress_block_init();
    launcher_icons();
    stage();
}
