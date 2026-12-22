// GoldenNote - Desktop input and song discovery.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <string_view>
namespace hui::app
{
struct SearchEdit
{
    bool selected = false;
    static void pop(std::string &s)
    {
        while (!s.empty())
        {
            auto c = static_cast<unsigned char>(s.back());
            s.pop_back();
            if ((c & 192) != 128)
                break;
        }
    }
    std::string apply(std::string text, std::string_view commands)
    {
        while (!commands.empty())
        {
            auto c = static_cast<unsigned char>(commands.front());
            if (c == 1)
                selected = !text.empty();
            else if (c == 8 || c == 23)
            {
                if (selected)
                    text.clear();
                else if (c == 8)
                    pop(text);
                else
                {
                    while (!text.empty() && text.back() == ' ')
                        pop(text);
                    while (!text.empty() && text.back() != ' ')
                        pop(text);
                }
                selected = false;
            }
            else if (c >= 32 && c != 127)
            {
                size_t n = 1;
                while (n < commands.size() && (commands[n] & 192) == 128)
                    ++n;
                if (selected)
                    text.clear();
                selected = false;
                if (text.size() + n <= 256)
                    text.append(commands.substr(0, n));
                commands.remove_prefix(n);
                continue;
            }
            commands.remove_prefix(1);
        }
        return text;
    }
};
} // namespace hui::app
