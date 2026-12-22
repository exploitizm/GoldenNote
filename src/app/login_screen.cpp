// youtube-tv - Sign-in, laid out like the TV's "Sign in to YouTube": the heading
// and two actions (a new code; "Not now", under a divider) on the
// left, the QR code, the address and the TV code on the right. It is the
// OAuth2 device flow: the code is confirmed on a phone or a computer. The
// service runs the flow and its poll on a worker; this screen only mirrors the
// snapshot and uploads the QR bitmap.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/login_screen.hpp"

#include "app/karaoke_layout.hpp"
#include "app/theme.hpp"
#include "app/thumbs.hpp"
#include "app/tv_layout.hpp"
#include "ui/components.hpp"
#include "ui/motion.hpp"
#include "yt/qr.hpp"
#include "yt/service.hpp"

#include <algorithm>
#include <string>

namespace hui::app
{
namespace
{

const TourStep kTour[] = {
    {1.4f, 0, Direction::none, "code"},
    {0.6f, 0, Direction::down, nullptr},
    {0.8f, 0, Direction::none, "not-now"},
    {0.6f, 0, Direction::up, nullptr},
    {0.8f, hui::action_bit(Action::west), Direction::none, nullptr},
};

const gfx::Color kInk = tv::kInk;
const gfx::Color kMuted = tv::kMuted;

// Left column: the heading, explanation, and two actions with a divider between them.
constexpr float kLeftX = 144.0f;
constexpr float kHeadSize = 68.0f;
constexpr float kHeadY = 230.0f; // centre line
constexpr float kExplainY = 308.0f;
constexpr gfx::Rect kAction{kLeftX, 404.0f, 575.0f, 90.0f};
constexpr float kGuestY = 836.0f; // the second action's top, under the divider
constexpr float kDividerY = 777.0f;
constexpr float kStatusY = 557.0f; // the flow's state, between the two
constexpr float kActionText = 30.0f;
// Right column: the QR on a white square, then the address and the code.
constexpr gfx::Rect kPanel{1086.0f, 155.0f, 540.0f, 540.0f};
constexpr float kRightCx = 1356.0f;
// The QR is built for the panel's inner area in device pixels; the draw
// call then renders it at almost exactly this size.
constexpr int kQrPixels = 480;

} // namespace

LoginScreen::LoginScreen(Context &context) : context_(context)
{
    seen_revision_ = context_.service.login_revision();
}

void LoginScreen::enter()
{
    announced_ = false;
    seen_signed_out_ = false;
    focus_ = 0;
    hints_[0] = {karaoke::confirm_button(context_.settings), "Choose"};
    hints_[1] = {ui::Button::square, "New code"};
    hints_[2] = {karaoke::back_button(context_.settings), "Back"};
    hint_count_ = 3;
    // App starts sign-in before showing this screen. Requesting it again here
    // could queue a second device flow behind the code the user sees.
    qr_texture_ = 0;
    qr_key_.clear();
}

void LoginScreen::build_qr(const std::string &url, const std::string &user_code)
{
    // Build the bitmap at the size it will be shown: the renderer samples
    // linearly, so a one-pixel-per-module texture would come out blurry.
    const int modules = yt::qr_modules(url);
    const int quiet = 4;
    const int scale = modules > 0 ? std::max(1, kQrPixels / (modules + quiet * 2)) : 1;
    yt::QrImage qr;
    if (!yt::make_qr(url, scale, &qr) || !qr.valid())
        return;
    const std::uint32_t texture =
        context_.thumbs.upload("qr:" + user_code, qr.rgba.data(), qr.width, qr.height);
    if (texture == 0)
        return;
    qr_texture_ = texture;
    qr_width_ = qr.width;
    qr_height_ = qr.height;
    qr_key_ = user_code;
}

void LoginScreen::new_code()
{
    // Drop the old QR and let the service start over.
    qr_texture_ = 0;
    qr_width_ = 0;
    qr_height_ = 0;
    qr_key_.clear();
    announced_ = false;
    context_.service.cancel_sign_in();
    context_.service.request_sign_in();
}

void LoginScreen::update(const InputFrame &input, float dt, ui::Feedback &feedback)
{
    clock_ += dt;
    hints_[0] = {karaoke::confirm_button(context_.settings), "Choose"};
    hints_[1] = {ui::Button::square, "New code"};
    hints_[2] = {karaoke::back_button(context_.settings), "Back"};
    hint_count_ = 3;

    const std::uint64_t revision = context_.service.login_revision();
    const yt::LoginView view = context_.service.login();
    if (revision != seen_revision_ || (qr_texture_ == 0 && !view.user_code.empty()))
    {
        seen_revision_ = revision;
        if (!view.user_code.empty() && view.user_code != qr_key_)
            build_qr(view.verification_url, view.user_code);
    }

    if (input.target >= 0)
        focus_ = input.target;
    if (input.is_pressed(Action::back))
    {
        // The app decides where the screen goes back to (the player, when the
        // sign-in was started from a failed playback).
        context_.nav.cancel_login = true;
        return;
    }
    if (input.nav == Direction::up && focus_ > 0)
    {
        focus_ = 0;
        feedback.play(audio::Cue::focus);
    }
    else if (input.nav == Direction::down && focus_ < 1)
    {
        focus_ = 1;
        feedback.play(audio::Cue::focus);
    }
    // Square is a shortcut for a new code, wherever the focus is.
    if (input.is_pressed(Action::west) || (input.is_pressed(Action::confirm) && focus_ == 0))
    {
        feedback.play(audio::Cue::select);
        new_code();
        return;
    }
    if (input.is_pressed(Action::confirm) && focus_ == 1)
    {
        feedback.play(audio::Cue::back);
        context_.nav.cancel_login = true;
        return;
    }

    const bool signed_in = context_.service.signed_in();
    if (!signed_in)
        seen_signed_out_ = true;
    if (seen_signed_out_ && (view.state == yt::Load::ready || signed_in))
    {
        if (!announced_)
        {
            announced_ = true;
            context_.toasts.push(ui::StatusKind::success, "Signed in");
        }
        // No navigation here: the app returns to the screen that asked for the
        // sign-in (and a player that was waiting retries by itself).
    }
}

void LoginScreen::draw(const Context &context, Frame &frame) const
{
    ui::Canvas canvas{frame.scene, context.fonts, frame.glass_texture, clock_};
    gfx::DrawList &list = canvas.list;
    const yt::LoginView view = context.service.login();

    // ---- left: the heading, explanation, the two actions ----
    ui::text(list, context.fonts.display, "Sign in to YouTube", kLeftX, kHeadY + kHeadSize * 0.36f,
             kHeadSize, kInk);
    ui::paragraph(list, context.fonts.regular,
                  "This uses YouTube's own sign-in on another device \u2014 any Google account "
                  "will do.",
                  kLeftX, kExplainY, 26.0f, 680.0f, 36.0f, kMuted, 2);

    static const char *const kLabels[] = {"Get a new code", "Not now"};
    for (int i = 0; i < 2; ++i)
    {
        const gfx::Rect row{kAction.x, i == 0 ? kAction.y : kGuestY, kAction.w, kAction.h};
        targets.add(row, i);
        const bool focused = focus_ == i;
        if (focused)
            list.rounded_rect(row, 16.0f, tv::kFocusPill);
        const gfx::Color ink = focused ? tv::kOnFocus : kInk;
        const float cx = row.x + 50.0f;
        const float cy = row.cy();
        if (i == 0)
        {
            // A circling arrow: an arc and its head.
            list.arc(cx, cy, 13.0f, 3.5f, 0.6f, 5.0f, ink);
            list.triangle({cx + 6.0f, cy - 20.0f, 12.0f, 12.0f}, ink, 0.0f, 1.5708f);
        }
        else
        {
            // Into the app: an arrow up to a bar.
            list.line(cx - 15.0f, cy, cx + 6.0f, cy, 3.5f, ink);
            list.line(cx + 6.0f, cy, cx - 3.0f, cy - 9.0f, 3.5f, ink);
            list.line(cx + 6.0f, cy, cx - 3.0f, cy + 9.0f, 3.5f, ink);
            list.line(cx + 14.0f, cy - 14.0f, cx + 14.0f, cy + 14.0f, 3.5f, ink);
        }
        ui::text(list, context.fonts.semibold, kLabels[i], row.x + 95.0f, cy + kActionText * 0.36f,
                 kActionText, ink);
    }
    list.rounded_rect({kLeftX + 47.0f, kDividerY, kAction.w - 94.0f, 2.0f}, 1.0f, tv::kDivider);

    // The state of the flow, quietly between the actions.
    if (view.state == yt::Load::loading && !view.user_code.empty())
    {
        const float pulse = ui::breathe(clock_);
        list.circle(kLeftX + 50.0f, kStatusY - 8.0f, 5.0f + 3.0f * pulse, tv::kAccent);
        ui::text(list, context.fonts.regular, "Waiting for you to confirm the code", kLeftX + 95.0f,
                 kStatusY, 26.0f, kMuted);
    }
    else if (view.state == yt::Load::failed)
    {
        const std::string error = view.error.empty() ? std::string("Sign-in failed") : view.error;
        ui::paragraph(list, context.fonts.regular, error, kLeftX + 95.0f, kStatusY, 26.0f, 600.0f,
                      34.0f, karaoke_theme().danger, 3);
    }

    // ---- right: the QR, the address, the code ----
    list.rounded_rect(kPanel, 28.0f, gfx::Color::rgb(0xffffff));
    if (qr_texture_ != 0 && qr_width_ > 0 && qr_height_ > 0)
    {
        const gfx::Rect inner = kPanel.inset(30.0f);
        const float scale = std::min(inner.w / static_cast<float>(qr_width_),
                                     inner.h / static_cast<float>(qr_height_));
        const float width = static_cast<float>(qr_width_) * scale;
        const float height = static_cast<float>(qr_height_) * scale;
        const gfx::Rect target{inner.x + (inner.w - width) * 0.5f,
                               inner.y + (inner.h - height) * 0.5f, width, height};
        list.image(qr_texture_, target, gfx::kFullUv, gfx::Color::rgb(0xffffff), 0.0f);
    }
    else
    {
        ui::text(list, context.fonts.regular, "Loading code...", kPanel.cx(), kPanel.cy(), 28.0f,
                 gfx::Color::rgb(0x555555), gfx::Align::center);
    }

    // The address without its scheme, as people type it.
    std::string url =
        view.verification_url.empty() ? std::string("google.com/device") : view.verification_url;
    for (const char *scheme : {"https://", "http://"})
    {
        if (url.rfind(scheme, 0) == 0)
            url.erase(0, std::char_traits<char>::length(scheme));
    }
    if (url.rfind("www.", 0) == 0)
        url.erase(0, 4);
    ui::text(list, context.fonts.regular, "Scan the QR code or go to", kRightCx,
             752.0f + 30.0f * 0.36f, 30.0f, kInk, gfx::Align::center);
    ui::text(list, context.fonts.display, url, kRightCx, 803.0f + 44.0f * 0.36f, 44.0f, kInk,
             gfx::Align::center);
    ui::text(list, context.fonts.regular, "Enter the code", kRightCx, 875.0f + 30.0f * 0.36f, 30.0f,
             kInk, gfx::Align::center);
    const std::string code = view.user_code.empty() ? std::string("----") : view.user_code;
    ui::text(list, context.fonts.display, code, kRightCx, 926.0f + 48.0f * 0.36f, 48.0f, kInk,
             gfx::Align::center, 2.0f);
}

std::span<const TourStep> LoginScreen::tour() const
{
    return kTour;
}

std::unique_ptr<Screen> make_login_screen(Context &context)
{
    return std::make_unique<LoginScreen>(context);
}

} // namespace hui::app
