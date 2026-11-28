// SPDX-License-Identifier: GPL-2.0-or-later
// Import a curve from any supported tool into a OneCurve profile.
//
//   Raw Accel settings.json            exact tables; formulas compiled with Raw Accel's code
//   YeetMouse .cfg / config.h / live   every mode (formulas follow its kernel driver)
//   leetmouse config.h / live          linear accel with caps, pre/post scale
//   maccel live / reset scripts / text linear, natural, synchronous
//   Custom Curve Pro .ccurve / p1.dat  spline model / exact driver samples
//   CustomCurve 4.x profiles.json      spline model
//   libinput custom (Hyprland, sway)   exact velocity table
//   any "speed value" point list       exact table (CSV/TSV/space)
#pragma once
#include <sys/stat.h>

#include "import/import_common.hpp"
#include "import/import_rawaccel.hpp"
#include "import/import_yeetmouse.hpp"
#include "import/import_maccel.hpp"
#include "import/import_customcurve.hpp"
#include "import/import_points.hpp"

namespace ocimp {

inline bool is_dir(const std::string& p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

inline bool file_exists(const std::string& p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

inline bool looks_like_ccp(const std::vector<std::string>& L)
{
    if (L.size() < 6) return false;
    std::vector<double> a, b, f;
    if (!ccp::nums(L[0], a) || !ccp::nums(L[1], b) || !ccp::nums(L[2], f)) return false;
    if (a.size() < 2 || a.size() != b.size() || a.size() != f.size()) return false;
    for (double v : f) if (v != 0 && v != 1) return false;
    return true;
}

static const char* const FORMATS =
    "rawaccel, yeetmouse, leetmouse, maccel, customcurve (.ccurve, p1.dat, 4.x profiles.json), libinput, points";

inline bool run(const std::string& path, const Options& o, Import& im, std::string& err)
{
    im = new_import("import");
    std::string from = lower(o.from);
    std::string src = path;

    // live drivers by name (Linux)
    for (const char* drv : { "yeetmouse", "leetmouse", "maccel" })
        if (lower(path) == drv && !file_exists(path)) src = std::string("/sys/module/") + drv + "/parameters";

    if (is_dir(src)) {
        std::map<std::string, std::string> kv;
        if (read_maccel_resets(src, kv)) return from_maccel_kv(kv, true, "saved parameters (" + src + ")", im, err, o);
        if (!read_param_dir(src, kv)) { err = src + ": no YeetMouse, leetmouse or maccel parameters found"; return false; }
        if (from == "maccel" || kv.count("sens_mult") || kv.count("decay_rate")) return from_maccel_kv(kv, true, "driver parameters", im, err, o);
        if (from == "leetmouse" || kv.count("prescalex") || kv.count("sensitivitycap")) return from_leetmouse_kv(kv, im, o, err);
        return from_yeetmouse_kv(kv, 's', im, err, o);
    }

    std::string text = read_file(src);
    if (text.empty()) {
        err = file_exists(src) ? src + " is empty" : "cannot read " + src;
        if (src.rfind("/sys/module/", 0) == 0) err = path + " is not loaded (no " + src + ")";
        return false;
    }
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF) text = text.substr(3);
    auto L = split_lines(text);
    size_t first = text.find_first_not_of(" \t\r\n");
    bool json = first != std::string::npos && text[first] == '{';

    if (from.empty()) {
        std::string tl = lower(text);
        if (json) from = text.find("\"Profiles\"") != std::string::npos ? "customcurve4" : "rawaccel";
        else if (looks_like_ccp(L)) {
            bool samples = false;
            for (auto& l : L) if (ocp::trim(l) == "---") samples = true;
            from = samples ? "p1dat" : "ccurve";
        }
        else if (tl.find("lut_data") != std::string::npos || tl.find("accelmode") != std::string::npos ||
                 tl.find("acceleration_mode") != std::string::npos || tl.find("accelerationmode") != std::string::npos)
            from = "yeetmouse";
        else if (tl.find("sens_cap") != std::string::npos || tl.find("pre_scale_x") != std::string::npos || tl.find("post_scale_x") != std::string::npos)
            from = "leetmouse";
        else if (tl.find("sens_mult") != std::string::npos || tl.find("decay_rate") != std::string::npos || tl.find("sync_speed") != std::string::npos)
            from = "maccel";
        else if (tl.find("points:") != std::string::npos && tl.find("curve") != std::string::npos)
            from = "onecurve";
        else {
            double step; std::vector<double> v;
            from = find_libinput_custom(text, step, v) ? "libinput" : "points";
        }
    }

    if (from == "rawaccel" || from == "customcurve4" || (from == "customcurve" && json)) {
        ocjson::Value root;
        if (!ocjson::parse(text, root, err)) { err = src + ": " + err; return false; }
        if (from == "rawaccel") return from_rawaccel_json(root, im, o, err);
        return from_customcurve4(root, im, o, err);
    }
    if (from == "p1dat" || (from == "customcurve" && looks_like_ccp(L) && text.find("---") != std::string::npos)) return from_p1dat(text, im, err);
    if (from == "ccurve" || from == "customcurve" || from == "ccp") return from_ccurve(text, im, err);
    if (from == "yeetmouse") {
        bool h = text.find("#define") != std::string::npos;
        return from_yeetmouse_kv(parse_kv(text), h ? 'h' : 'c', im, err, o);
    }
    if (from == "leetmouse") return from_leetmouse_kv(parse_kv(text), im, o, err);
    if (from == "maccel") return from_maccel_kv(parse_kv(text), false, "settings", im, err, o);
    if (from == "libinput" || from == "hyprland") return from_libinput(text, im, err);
    if (from == "points" || from == "csv") return from_points(text, im, o, err);
    if (from == "onecurve") { err = src + " is already a OneCurve profile (use it directly: onecurve apply / show)"; return false; }
    err = "unknown format '" + o.from + "' (known: " + FORMATS + ")";
    return false;
}

} // namespace ocimp

// Returns false with err set on failure; notes collects what the user should know.
inline bool oc_import(const std::string& path, const ocimp::Options& o, oc_profile& p,
                      std::string& source, std::vector<std::string>& notes,
                      std::vector<std::string>& warnings, std::string& err)
{
    ocimp::Import im;
    if (!ocimp::run(path, o, im, err)) return false;
    if (!ocimp::finalize(im, o, err)) return false;
    p = im.p;
    source = im.source;
    notes = im.notes;
    warnings = im.warnings;
    return true;
}
