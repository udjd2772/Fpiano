#include "Presets/PresetLibrary.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace sfim {
namespace {
fs::path u8p(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string str(const fs::path& p) { const auto u = p.u8string(); return {u.begin(), u.end()}; }
std::string lower(std::string s) { for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }

int utf8SequenceLength(const std::string& text, size_t pos) {
    const auto byte = [&](size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char lead = byte(pos);
    if (lead < 0x80) return 1;
    int length = lead >= 0xC2 && lead <= 0xDF ? 2
               : lead >= 0xE0 && lead <= 0xEF ? 3
               : lead >= 0xF0 && lead <= 0xF4 ? 4 : 0;
    if (length == 0 || pos + size_t(length) > text.size()) return 0;
    for (int i = 1; i < length; ++i)
        if ((byte(pos + size_t(i)) & 0xC0u) != 0x80u) return 0;
    const unsigned char second = byte(pos + 1);
    if ((lead == 0xE0 && second < 0xA0) || (lead == 0xED && second >= 0xA0)
        || (lead == 0xF0 && second < 0x90) || (lead == 0xF4 && second > 0x8F)) return 0;
    return length;
}

std::string safeFileStem(const std::string& name) {
    std::string safe;
    for (size_t i = 0; i < name.size();) {
        const int length = utf8SequenceLength(name, i);
        if (length == 0) { if (safe.size() < 80) safe += '_'; ++i; continue; }
        if (length == 1) {
            const unsigned char c = static_cast<unsigned char>(name[i]);
            const bool allowed = std::isalnum(c) != 0 || c == '-' || c == '_' || c == ' ';
            if (safe.size() < 80) safe += allowed ? char(c) : '_';
        } else {
            if (safe.size() + size_t(length) > 80) break;
            safe.append(name, i, size_t(length));
        }
        i += size_t(length);
        if (safe.size() >= 80) break;
    }
    while (!safe.empty() && (safe.back() == ' ' || safe.back() == '.')) safe.pop_back();
    std::string reserved = safe;
    const auto dot = reserved.find('.');
    if (dot != std::string::npos) reserved.resize(dot);
    for (auto& c : reserved) c = char(std::toupper(static_cast<unsigned char>(c)));
    const bool deviceName = reserved == "CON" || reserved == "PRN" || reserved == "AUX" || reserved == "NUL"
        || (reserved.size() == 4 && (reserved.rfind("COM", 0) == 0 || reserved.rfind("LPT", 0) == 0)
            && reserved[3] >= '1' && reserved[3] <= '9');
    if (deviceName) safe.insert(safe.begin(), '_');
    return safe.empty() ? "instrument" : safe;
}

using Factory = InstrumentProfile (*)();
constexpr Factory kBuiltIns[] = {makeDefaultPiano, makeElectricPiano, makeDrawbarOrgan, makeNylonGuitar};
} // namespace

void PresetLibrary::setDirectory(const std::string& d) {
    dir = d;
    std::error_code ec;
    fs::create_directories(u8p(dir), ec);
    favorites.clear();
    std::ifstream f(u8p(dir) / "favorites.txt");
    std::string line;
    while (std::getline(f, line)) if (!line.empty()) favorites.insert(line);
    refresh();
}

void PresetLibrary::refresh() {
    ++changes;
    entries.clear();
    for (const auto make : kBuiltIns) {
        const auto p = make();
        entries.push_back({p.name, p.category, "", favorites.count(p.name) > 0, true});
    }
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(u8p(dir), ec), end; it != end && !ec; it.increment(ec))
        if (it->path().extension() == ".sfim") files.push_back(it->path());
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        InstrumentProfile p;
        std::string error;
        if (InstrumentProfile::loadFile(str(f), p, error))
            entries.push_back({p.name, p.category, str(f), favorites.count(p.name) > 0, false});
    }
}

std::vector<int> PresetLibrary::search(const std::string& text, const std::string& category, bool favOnly) const {
    std::vector<int> r;
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        if (favOnly && !e.favorite) continue;
        if (!category.empty() && e.category != category) continue;
        if (lower(e.name).find(lower(text)) == std::string::npos) continue;
        r.push_back(int(i));
    }
    return r;
}

std::vector<std::string> PresetLibrary::categories() const {
    std::set<std::string> s;
    for (const auto& e : entries) s.insert(e.category);
    return {s.begin(), s.end()};
}

bool PresetLibrary::valid(int i, std::string& error) const {
    if (i >= 0 && i < int(entries.size())) return true;
    error = "no preset selected";
    return false;
}

bool PresetLibrary::load(int i, InstrumentProfile& out, std::string& error) const {
    if (!valid(i, error)) return false;
    if (entries[size_t(i)].builtIn) { out = kBuiltIns[i](); return true; }
    return InstrumentProfile::loadFile(entries[size_t(i)].path, out, error);
}

std::string PresetLibrary::uniquePath(const std::string& name) const {
    const std::string safe = safeFileStem(name);
    fs::path p = u8p(dir) / u8p(safe + ".sfim");
    std::error_code ec;
    for (int i = 2; fs::exists(p, ec) && !ec; ++i)
        p = u8p(dir) / u8p(safe + " " + std::to_string(i) + ".sfim");
    return str(p);
}

bool PresetLibrary::add(const InstrumentProfile& p, std::string& error) {
    if (!p.saveFile(uniquePath(p.name), error)) return false;
    refresh();
    return true;
}

bool PresetLibrary::duplicate(int i, std::string& error) {
    InstrumentProfile p;
    if (!load(i, p, error)) return false;
    p.name += " copy";
    return add(p, error);
}

bool PresetLibrary::rename(int i, const std::string& newName, std::string& error) {
    if (!valid(i, error)) return false;
    const auto e = entries[size_t(i)];
    if (e.builtIn) { error = "built-in instruments cannot be renamed (duplicate first)"; return false; }
    if (newName.empty()) { error = "name is empty"; return false; }
    if (newName == e.name) { error.clear(); return true; }
    InstrumentProfile p;
    if (!load(i, p, error)) return false;
    p.name = newName;
    const std::string target = uniquePath(newName);
    if (!p.saveFile(target, error)) return false;

    const bool wasFavorite = favorites.erase(e.name) > 0;
    if (wasFavorite) {
        favorites.insert(newName);
        if (!saveFavorites(error)) {
            favorites.erase(newName);
            favorites.insert(e.name);
            std::error_code cleanup;
            fs::remove(u8p(target), cleanup);
            std::string ignored;
            saveFavorites(ignored);
            return false;
        }
    }

    std::error_code ec;
    const bool removed = fs::remove(u8p(e.path), ec);
    if (!removed || ec) {
        if (wasFavorite) {
            favorites.erase(newName);
            favorites.insert(e.name);
            std::string ignored;
            saveFavorites(ignored);
        }
        std::error_code cleanup;
        fs::remove(u8p(target), cleanup);
        error = ec ? "cannot remove old preset: " + ec.message() : "old preset no longer exists";
        return false;
    }
    refresh();
    error.clear();
    return true;
}

bool PresetLibrary::remove(int i, std::string& error) {
    if (!valid(i, error)) return false;
    if (entries[size_t(i)].builtIn) { error = "built-in instruments cannot be deleted"; return false; }
    std::error_code ec;
    if (!fs::remove(u8p(entries[size_t(i)].path), ec)) { error = "delete failed: " + ec.message(); return false; }
    refresh();
    return true;
}

bool PresetLibrary::toggleFavorite(int i, std::string& error) {
    if (!valid(i, error)) return false;
    const auto n = entries[size_t(i)].name;
    if (!favorites.erase(n)) favorites.insert(n);
    refresh();
    return saveFavorites(error);
}

bool PresetLibrary::saveFavorites(std::string& error) const {
    std::ofstream f(u8p(dir) / "favorites.txt", std::ios::trunc);
    for (const auto& n : favorites) f << n << '\n';
    if (!f) { error = "cannot save favourites"; return false; }
    return true;
}

} // namespace sfim
