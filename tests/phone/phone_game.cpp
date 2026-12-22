// GoldenNote - The phones, their server and the scoring without the rest of the game, so that
// ThreadSanitizer can watch the server's thread beside the frame thread.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pc_sing.hpp"
#include <cstdlib>
#include <cstring>

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    const int fd = std::atoi(argv[2]);
    return std::strcmp(argv[1], "--calibrate") == 0 ? hui::pc::calibration_test(fd)
                                                    : hui::pc::phone_test(fd);
}
