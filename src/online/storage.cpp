// GoldenNote - Local persistence for online singer names and saved room seat (never logged).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/storage.hpp"

#include "core/save_file.hpp"
#include "third_party/yyjson/yyjson.h"

#if defined(_WIN32)
#include "windows/files.hpp"
#endif

#include <cstdio>
#include <cstdlib>

namespace hui::online
{

std::string online_data_path(const std::string &data_root)
{
    if (data_root.empty())
        return {};
    if (data_root.back() == '/' || data_root.back() == '\\')
        return data_root + "online.json";
    return data_root + "/online.json";
}

OnlineData load_online_data(const std::string &data_root)
{
    OnlineData out;
    const std::string path = online_data_path(data_root);
    if (path.empty())
        return out;
    std::string bytes;
    if (!hui::save::read_file(path, &bytes, 16384))
        return out;

    yyjson_doc *doc = yyjson_read(bytes.data(), bytes.size(), 0);
    if (doc == nullptr)
        return out;
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (root != nullptr && yyjson_is_obj(root))
    {
        if (yyjson_val *nv = yyjson_obj_get(root, "names");
            nv != nullptr && yyjson_is_arr(nv) && yyjson_arr_size(nv) == kMaxLocalSingers)
        {
            bool all_ok = true;
            for (std::size_t i = 0; i < kMaxLocalSingers; ++i)
            {
                yyjson_val *item = yyjson_arr_get(nv, i);
                if (item == nullptr || !yyjson_is_arr(item) || yyjson_arr_size(item) != 3)
                {
                    all_ok = false;
                    break;
                }
                yyjson_val *a = yyjson_arr_get(item, 0);
                yyjson_val *b = yyjson_arr_get(item, 1);
                yyjson_val *c = yyjson_arr_get(item, 2);
                if (!yyjson_is_int(a) || !yyjson_is_int(b) || !yyjson_is_int(c))
                {
                    all_ok = false;
                    break;
                }
                const int w1 = static_cast<int>(yyjson_get_sint(a));
                const int w2 = static_cast<int>(yyjson_get_sint(b));
                const int num = static_cast<int>(yyjson_get_sint(c));
                if (w1 < 0 || w1 > kMaxWordIndex || w2 < 0 || w2 > kMaxWordIndex || num < 0 ||
                    num > kMaxNameNumber)
                {
                    all_ok = false;
                    break;
                }
                out.names[i] = {w1, w2, num};
            }
            out.has_names = all_ok;
        }
        if (yyjson_val *rv = yyjson_obj_get(root, "room"); rv != nullptr && yyjson_is_obj(rv))
        {
            yyjson_val *cv = yyjson_obj_get(rv, "code");
            yyjson_val *sv = yyjson_obj_get(rv, "seat");
            yyjson_val *kv = yyjson_obj_get(rv, "secret");
            if (yyjson_is_str(cv) && yyjson_is_int(sv) && yyjson_is_str(kv))
            {
                SavedRoom r;
                r.code.assign(yyjson_get_str(cv), yyjson_get_len(cv));
                r.seat = static_cast<int>(yyjson_get_sint(sv));
                r.secret.assign(yyjson_get_str(kv), yyjson_get_len(kv));
                if (is_valid_room_code(r.code) && r.seat >= 1 && r.seat <= kMaxConsoles &&
                    is_valid_hex32(r.secret, false))
                {
                    out.room = std::move(r);
                }
            }
        }
    }
    yyjson_doc_free(doc);
    return out;
}

bool save_online_data(const std::string &data_root, const OnlineData &data)
{
    const std::string path = online_data_path(data_root);
    if (path.empty())
        return false;
    (void)hui::save::ensure_directory(data_root);

    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_int(doc, root, "version", 1);

    if (data.has_names)
    {
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        for (const SingerName &n : data.names)
        {
            yyjson_mut_val *item = yyjson_mut_arr(doc);
            yyjson_mut_arr_add_int(doc, item, n.first);
            yyjson_mut_arr_add_int(doc, item, n.second);
            yyjson_mut_arr_add_int(doc, item, n.number);
            yyjson_mut_arr_append(arr, item);
        }
        yyjson_mut_obj_add_val(doc, root, "names", arr);
    }

    if (data.room && is_valid_room_code(data.room->code) && data.room->seat >= 1 &&
        data.room->seat <= kMaxConsoles && is_valid_hex32(data.room->secret, false))
    {
        yyjson_mut_val *ro = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_strncpy(doc, ro, "code", data.room->code.data(), data.room->code.size());
        yyjson_mut_obj_add_int(doc, ro, "seat", data.room->seat);
        yyjson_mut_obj_add_strncpy(doc, ro, "secret", data.room->secret.data(),
                                   data.room->secret.size());
        yyjson_mut_obj_add_val(doc, root, "room", ro);
    }

    std::size_t len = 0;
    char *raw = yyjson_mut_write(doc, 0, &len);
    yyjson_mut_doc_free(doc);
    if (raw == nullptr)
        return false;
    const bool ok = hui::save::write_atomic(path, std::string_view(raw, len)).empty();
    std::free(raw);
    return ok;
}

void delete_online_data(const std::string &data_root)
{
    const std::string path = online_data_path(data_root);
    if (!path.empty())
    {
#if defined(_WIN32)
        (void)hui::windows::delete_file(path);
#else
        (void)std::remove(path.c_str());
#endif
    }
}

bool ensure_names(OnlineData &data, std::uint64_t *rng_state)
{
    if (data.has_names)
        return false;
    for (int i = 0; i < kMaxLocalSingers; ++i)
    {
        const SingerName *prev = i > 0 ? &data.names[static_cast<std::size_t>(i - 1)] : nullptr;
        data.names[static_cast<std::size_t>(i)] = make_random_name(rng_state, prev);
    }
    data.has_names = true;
    return true;
}

} // namespace hui::online
