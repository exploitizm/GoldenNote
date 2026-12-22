// GoldenNote - Host harness exercising ps4/http_ps4.cpp against a local HTTPS server.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "../ps4/ca_bundle.hpp"
#include "yt/http.hpp"

#include <cstdio>
#include <string>

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s <ca_path_or_empty> <url>\n", argv[0]);
        return 2;
    }
    hui::ps4::set_ca_bundle_override(argv[1]);
    yt::http::Request req;
    req.url = argv[2];
    req.method = "GET";
    req.timeout_s = 5;
    const yt::http::Response res = yt::http::perform(req);
    std::printf("status=%ld\nerror=%s\nbody=%s\n", res.status, res.error.c_str(), res.body.c_str());
    std::printf("family=%s\n", res.peer_family);
    return 0;
}
