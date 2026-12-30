#include "config.h"
#include "common.h"
#include "json.h"

const wchar_t* APP_NAME_CN = L"猛兽派对自动钓鱼";
const wchar_t* APP_VERSION = L"1.0";
const wchar_t* APP_DIR_NAME = L"PartyAnimalsFishingBot";

const std::vector<std::string>& roi_keys() {
    static const std::vector<std::string> k = { "exclaim", "catch_banner", "sys_msg", "extend_dialog", "bottom_hint" };
    return k;
}

const std::vector<std::string>& keyword_keys() {
    static const std::vector<std::string> k = {
        "bucket_full", "no_bait", "escaped", "caught", "extend", "yes",
        "hint_charge", "hint_reel", "hint_collect", "hint_casting"
    };
    return k;
}

std::map<std::string, Roi> default_roi() {
    return {
        { "exclaim",       { 0.4, 0.33, 0.6, 0.58 } },
        { "catch_banner",  { 0.3, 0.02, 0.7, 0.2 } },
        { "sys_msg",       { 0.25, 0.27, 0.75, 0.36 } },
        { "extend_dialog", { 0.36, 0.33, 0.64, 0.6 } },
        { "bottom_hint",   { 0.35, 0.74, 0.65, 0.97 } },
    };
}

std::map<std::string, std::vector<std::string>> default_keywords() {
    return {
        { "bucket_full",  { "鱼桶满了", "鱼桶满", "桶满" } },
        { "no_bait",      { "鱼饵不足", "鱼饵不够", "没有鱼饵" } },
        { "escaped",      { "逃跑了", "逃跑", "张力爆表", "没有及时收线", "跑了" } },
        { "caught",       { "钓到了", "钓到", "首次捕获" } },
        { "extend",       { "延长", "本局游戏将" } },
        { "yes",          { "是" } },
        { "hint_charge",  { "蓄力" } },
        { "hint_reel",    { "收线", "结束钓鱼" } },
        { "hint_collect", { "收起" } },
        { "hint_casting", { "抛竿" } },
    };
}

std::wstring roi_label_cn(const std::string& key) {
    if (key == "exclaim") return L"感叹号识别区";
    if (key == "catch_banner") return L"钓到鱼提示区";
    if (key == "sys_msg") return L"系统提示区(鱼桶满/饵不足/逃跑)";
    if (key == "extend_dialog") return L"延时弹窗区";
    if (key == "bottom_hint") return L"底部按键提示区";
    return L"";
}

std::wstring roi_color_hex(const std::string& key) {
    if (key == "exclaim") return L"#FFD400";
    if (key == "catch_banner") return L"#FF5A5A";
    if (key == "sys_msg") return L"#4FC3F7";
    if (key == "extend_dialog") return L"#B388FF";
    if (key == "bottom_hint") return L"#69F0AE";
    return L"#FFFFFF";
}

Config::Config() {
    roi = default_roi();
    keywords = default_keywords();
}

static bool json_to_roi(const Json& j, Roi& r) {
    if (!j.is_arr() || j.a.size() != 4) return false;
    for (int i = 0; i < 4; i++) {
        if (!j.a[i].is_num()) return false;
        r.data()[i] = j.a[i].as_num();
    }
    return true;
}

static Json roi_to_json(const Roi& r) {
    Json arr = Json::arr();
    for (int i = 0; i < 4; i++) arr.push(Json::num(r.data()[i], false));
    return arr;
}

static Config config_from_json(const Json& d) {
    Config c;
    if (!d.is_obj()) return c;
    auto has = [&](const char* k) { return d.has(k) && !d.get(k).is_null(); };
    if (has("cast_ms")) c.cast_ms = (int)d.get("cast_ms").as_num(c.cast_ms);
    if (has("wait_bite_timeout_s")) c.wait_bite_timeout_s = d.get("wait_bite_timeout_s").as_num(c.wait_bite_timeout_s);
    if (has("reel_timeout_s")) c.reel_timeout_s = d.get("reel_timeout_s").as_num(c.reel_timeout_s);
    if (has("catch_wait_ms")) c.catch_wait_ms = (int)d.get("catch_wait_ms").as_num(c.catch_wait_ms);
    if (has("poll_interval_ms")) c.poll_interval_ms = (int)d.get("poll_interval_ms").as_num(c.poll_interval_ms);
    if (has("hotkey_start")) c.hotkey_start = d.get("hotkey_start").as_str(c.hotkey_start);
    if (has("hotkey_stop")) c.hotkey_stop = d.get("hotkey_stop").as_str(c.hotkey_stop);
    if (has("hotkey_focus")) c.hotkey_focus = d.get("hotkey_focus").as_str(c.hotkey_focus);
    if (has("focus_interval_s")) c.focus_interval_s = (int)d.get("focus_interval_s").as_num(c.focus_interval_s);
    if (has("focus_on_start")) c.focus_on_start = d.get("focus_on_start").as_bool(c.focus_on_start);
    if (has("legendary_screenshot")) c.legendary_screenshot = d.get("legendary_screenshot").as_bool(c.legendary_screenshot);
    if (has("extend_count")) c.extend_count = (int)d.get("extend_count").as_num(c.extend_count);
    if (has("verify_bottom_hint")) c.verify_bottom_hint = d.get("verify_bottom_hint").as_bool(c.verify_bottom_hint);
    if (has("anti_kick")) c.anti_kick = d.get("anti_kick").as_bool(c.anti_kick);
    if (has("sound_pc")) c.sound_pc = d.get("sound_pc").as_bool(c.sound_pc);
    if (has("debug")) c.debug = d.get("debug").as_bool(c.debug);
    if (has("tension_enabled")) c.tension_enabled = d.get("tension_enabled").as_bool(c.tension_enabled);
    if (has("tension_min")) c.tension_min = (int)d.get("tension_min").as_num(c.tension_min);
    if (has("tension_max")) c.tension_max = (int)d.get("tension_max").as_num(c.tension_max);
    if (d.has("roi") && d.get("roi").is_obj()) {
        for (auto& kv : d.get("roi").o) {
            Roi r;
            if (json_to_roi(kv.second, r)) c.roi[kv.first] = r;
        }
    }
    if (d.has("keywords") && d.get("keywords").is_obj()) {
        for (auto& kv : d.get("keywords").o) {
            if (!kv.second.is_arr()) continue;
            std::vector<std::string> kws;
            for (auto& e : kv.second.a) if (e.is_str()) kws.push_back(e.s);
            c.keywords[kv.first] = kws;
        }
    }
    return c;
}

static Json config_to_json(const Config& c) {
    Json d = Json::obj();
    d.set("cast_ms", Json::integer(c.cast_ms));
    d.set("wait_bite_timeout_s", Json::num(c.wait_bite_timeout_s, false));
    d.set("reel_timeout_s", Json::num(c.reel_timeout_s, false));
    d.set("catch_wait_ms", Json::integer(c.catch_wait_ms));
    d.set("poll_interval_ms", Json::integer(c.poll_interval_ms));
    d.set("hotkey_start", Json::str(c.hotkey_start));
    d.set("hotkey_stop", Json::str(c.hotkey_stop));
    d.set("hotkey_focus", Json::str(c.hotkey_focus));
    d.set("focus_interval_s", Json::integer(c.focus_interval_s));
    d.set("focus_on_start", Json::boolean(c.focus_on_start));
    d.set("legendary_screenshot", Json::boolean(c.legendary_screenshot));
    d.set("extend_count", Json::integer(c.extend_count));
    d.set("verify_bottom_hint", Json::boolean(c.verify_bottom_hint));
    d.set("anti_kick", Json::boolean(c.anti_kick));
    d.set("sound_pc", Json::boolean(c.sound_pc));
    d.set("debug", Json::boolean(c.debug));
    d.set("tension_enabled", Json::boolean(c.tension_enabled));
    d.set("tension_min", Json::integer(c.tension_min));
    d.set("tension_max", Json::integer(c.tension_max));
    Json ro = Json::obj();
    for (auto& k : roi_keys()) {
        auto it = c.roi.find(k);
        if (it != c.roi.end()) ro.set(k, roi_to_json(it->second));
    }
    for (auto& kv : c.roi) if (!ro.has(kv.first)) ro.set(kv.first, roi_to_json(kv.second));
    d.set("roi", ro);
    Json kw = Json::obj();
    for (auto& k : keyword_keys()) {
        auto it = c.keywords.find(k);
        if (it != c.keywords.end()) {
            Json arr = Json::arr();
            for (auto& s : it->second) arr.push(Json::str(s));
            kw.set(k, arr);
        }
    }
    for (auto& kv : c.keywords) {
        if (kw.has(kv.first)) continue;
        Json arr = Json::arr();
        for (auto& s : kv.second) arr.push(Json::str(s));
        kw.set(kv.first, arr);
    }
    d.set("keywords", kw);
    return d;
}

std::wstring config_path_w() {
    return join_path(user_data_dir(), L"config.json");
}

Config Config::load() {
    std::wstring p = config_path_w();
    std::string text;
    if (!path_exists(p) || !read_file_utf8(p, text)) return Config();
    try {
        bool ok = false;
        Json j = Json::parse(text, &ok);
        if (!ok) return Config();
        return config_from_json(j);
    } catch (...) {
        return Config();
    }
}

std::wstring Config::save_to(const std::wstring& path) const {
    size_t pos = path.find_last_of(L"\\/");
    if (pos != std::wstring::npos) ensure_dir(path.substr(0, pos));
    Json j = config_to_json(*this);
    write_file_utf8(path, j.dump(2));
    return path;
}

std::wstring Config::save() const {
    return save_to(config_path_w());
}
