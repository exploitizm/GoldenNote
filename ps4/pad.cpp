// GoldenNote - DualShock 4 input through PS4 scePad.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/pad.hpp"

#include "platform/ps5/system.hpp"

#include <orbis/Pad.h>
#include <orbis/UserService.h>

#include <cstddef>
#include <cstdint>

namespace hui::ps5
{

namespace
{

constexpr int kAlreadyInitialized = static_cast<int>(0x80960003);

} // namespace

Pad::~Pad()
{
    close();
}

bool Pad::open()
{
    const int init = sceUserServiceInitialize(nullptr);
    owns_user_service_ = init == 0;
    if (init != 0 && init != kAlreadyInitialized)
        sys::log("[PS4] pad sceUserServiceInitialize=0x%08x", static_cast<unsigned>(init));
    if (sceUserServiceGetInitialUser(&user_) != 0)
    {
        sys::log("[PS4] pad no initial user");
        return false;
    }
    const int pad_init = scePadInit();
    if (pad_init != 0)
        sys::log("[PS4] pad scePadInit=0x%08x", static_cast<unsigned>(pad_init));

    for (int attempt = 0; attempt < 20; ++attempt)
    {
        handle_ = scePadOpen(user_, 0, 0, nullptr);
        if (handle_ >= 0)
        {
            sys::log("[PS4] pad open user=0x%08x handle=%d attempts=%d",
                     static_cast<unsigned>(user_), handle_, attempt + 1);
            return true;
        }
        sys::sleep_us(50000);
    }
    sys::log("[PS4] pad scePadOpen failed=0x%08x", static_cast<unsigned>(handle_));
    handle_ = -1;
    return false;
}

void Pad::set_light_bar(std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    const std::uint32_t packed =
        (static_cast<std::uint32_t>(r) << 16) | (static_cast<std::uint32_t>(g) << 8) | b;
    if (handle_ < 0 || packed == light_bar_)
        return;
    light_bar_ = packed;
    OrbisPadColor color{r, g, b, 0};
    scePadSetLightBar(handle_, &color);
}

void Pad::rumble(float strength, float seconds)
{
    if (handle_ < 0 || strength <= 0.0f || seconds <= 0.0f)
        return;
    const float clamped = strength > 1.0f ? 1.0f : strength;
    OrbisPadVibeParam vibration{};
    vibration.lgMotor =
        static_cast<std::uint8_t>(clamped > 0.6f ? (clamped - 0.6f) * 2.5f * 255.0f : 0.0f);
    vibration.smMotor = static_cast<std::uint8_t>(clamped * 255.0f);
    scePadSetVibration(handle_, &vibration);
    rumble_left_ = seconds;
}

void Pad::tick(float dt)
{
    if (rumble_left_ <= 0.0f)
        return;
    rumble_left_ -= dt;
    if (rumble_left_ <= 0.0f && handle_ >= 0)
    {
        OrbisPadVibeParam stop{0, 0};
        scePadSetVibration(handle_, &stop);
    }
}

void Pad::close()
{
    if (handle_ >= 0)
    {
        OrbisPadVibeParam stop{0, 0};
        scePadSetVibration(handle_, &stop);
        scePadClose(handle_);
    }
    handle_ = -1;
    if (owns_user_service_)
    {
        sceUserServiceTerminate();
        owns_user_service_ = false;
    }
}

std::size_t Pad::read(std::span<PadSample> out)
{
    if (out.empty())
        return 0;
    if (handle_ < 0)
    {
        out[0] = PadSample{};
        return 1;
    }
    OrbisPadData raw[64];
    const std::size_t cap = out.size() < 64 ? out.size() : 64;
    const int n = scePadRead(handle_, raw, static_cast<int>(cap));
    if (n <= 0)
    {
        out[0] = PadSample{};
        return 1;
    }
    for (int i = 0; i < n; ++i)
    {
        PadSample s{};
        s.buttons = raw[i].buttons;
        s.left_x = raw[i].leftStick.x;
        s.left_y = raw[i].leftStick.y;
        s.right_x = raw[i].rightStick.x;
        s.right_y = raw[i].rightStick.y;
        s.l2 = raw[i].analogButtons.l2;
        s.r2 = raw[i].analogButtons.r2;
        s.connected = raw[i].connected != 0;
        s.timestamp_us = raw[i].timestamp;
        out[static_cast<std::size_t>(i)] = s;
    }
    return static_cast<std::size_t>(n);
}

} // namespace hui::ps5
