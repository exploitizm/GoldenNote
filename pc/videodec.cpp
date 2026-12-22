// GoldenNote - The shared player always takes its software path on Linux.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/videodec.hpp"

namespace hui::ps5
{
bool videodec_supports(yt::Codec)
{
    return false;
}
int videodec_imports_reachable()
{
    return 0;
}
struct HardwareDecoder::Session
{
};
HardwareDecoder::HardwareDecoder() = default;
HardwareDecoder::~HardwareDecoder() = default;
HardwareDecoder::HardwareDecoder(HardwareDecoder &&) noexcept = default;
HardwareDecoder &HardwareDecoder::operator=(HardwareDecoder &&) noexcept = default;
bool HardwareDecoder::open(yt::Codec, int, int, std::string *error)
{
    if (error)
        *error = "Videodec2 unavailable on PC";
    return false;
}
bool HardwareDecoder::ready() const
{
    return false;
}
bool HardwareDecoder::decode(const std::uint8_t *, std::size_t, std::int64_t, DecodedPicture &,
                             std::string *)
{
    return false;
}
bool HardwareDecoder::flush(DecodedPicture &, std::string *)
{
    return false;
}
bool HardwareDecoder::reset(std::string *)
{
    return false;
}
void HardwareDecoder::close()
{
}
void HardwareDecoder::release_picture(int)
{
}
int HardwareDecoder::free_slots() const
{
    return 0;
}
int HardwareDecoder::held_by_caller() const
{
    return 0;
}
int HardwareDecoder::slot_count() const
{
    return 0;
}
} // namespace hui::ps5
